/* SPDX-License-Identifier: GPL-3.0-only */
/* O lado nativo de ShareService (codifica) e PlayerActivity (decodifica). */
#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <media/NdkMediaCodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "discover.h"
#include "platform.h"
#include "receive.h"
#include "serve.h"
#include "video.h"

#define LOG(...) __android_log_print(ANDROID_LOG_WARN, "sharescreen", __VA_ARGS__)
#define FLAG_CONFIG 2
#define BITRATE_MIN 2000000
#define BITRATE_MAX 60000000

static JavaVM *vm;

JNIEXPORT jint JNI_OnLoad(JavaVM *v, void *reserved)
{
    (void)reserved;
    vm = v;
    return JNI_VERSION_1_6;
}

static jmethodID method(JNIEnv *env, jobject o, const char *name, const char *type)
{
    jclass c = (*env)->GetObjectClass(env, o);
    jmethodID m = (*env)->GetMethodID(env, c, name, type);

    (*env)->DeleteLocalRef(env, c);
    return m;
}

static bool failed(JNIEnv *env)
{
    if (!(*env)->ExceptionCheck(env))
        return false;
    (*env)->ExceptionDescribe(env);
    (*env)->ExceptionClear(env);
    return true;
}

/* ---- transmitir ---- */

static struct share {
    struct serve serve;
    pthread_t thread;
    bool started;
    jobject service;
    int max_fps, lines;
    atomic_bool on, rotated;
    atomic_int fps, kbps;
} share;

/* Há codificadores que recusam alguns dos ajustes: cada nível abre mão de mais um pouco. */
enum { PLAIN, TUNED, FASTEST, LEVELS };

static AMediaCodec *configure_encoder(int w, int h, int hz, int bitrate, int level)
{
    AMediaCodec *codec = AMediaCodec_createEncoderByType("video/avc");
    AMediaFormat *f;
    media_status_t r;

    if (!codec)
        return NULL;
    f = AMediaFormat_new();
    AMediaFormat_setString(f, "mime", "video/avc");
    AMediaFormat_setInt32(f, "width", w);
    AMediaFormat_setInt32(f, "height", h);
    AMediaFormat_setInt32(f, "bitrate", bitrate);
    AMediaFormat_setInt32(f, "frame-rate", hz);
    /* o TCP não perde nada: um quadro inteiro de tempos em tempos só faria uma onda de atraso */
    AMediaFormat_setInt32(f, "i-frame-interval", level >= TUNED ? 600 : 10);
    AMediaFormat_setInt32(f, "color-format", 0x7F000789); /* COLOR_FormatSurface */
    AMediaFormat_setInt32(f, "color-standard", 1); /* BT.709 */
    AMediaFormat_setInt32(f, "color-range", 2); /* limitada */
    AMediaFormat_setInt32(f, "color-transfer", 3); /* SDR */
    /* sem isto uma tela parada ficaria para sempre com a qualidade do primeiro quadro */
    AMediaFormat_setInt64(f, "repeat-previous-frame-after", 100000);
    if (share.max_fps)
        AMediaFormat_setFloat(f, "max-fps-to-encoder", (float)share.max_fps);
    if (level >= TUNED) {
        AMediaFormat_setInt32(f, "priority", 0);
        /* com folga: na taxa justa, o chip desacelera até levar um quadro inteiro por quadro */
        AMediaFormat_setInt32(f, "operating-rate", level == FASTEST && hz < 240 ? 240 : hz);
        AMediaFormat_setInt32(f, "vendor.qti-ext-enc-low-latency.enable", 1);
        AMediaFormat_setInt32(f, "vendor.rtc-ext-enc-low-latency.enable", 1); /* Exynos */
        AMediaFormat_setInt32(f, "latency", 1);
        AMediaFormat_setInt32(f, "max-bframes", 0);
        AMediaFormat_setInt32(f, "bitrate-mode", 2); /* CBR */
    }
    r = AMediaCodec_configure(codec, f, NULL, NULL, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(f);
    if (r == AMEDIA_OK)
        return codec;
    AMediaCodec_delete(codec);
    return NULL;
}

/* A resolução da tela, ou a maior que o aparelho consegue codificar. */
static AMediaCodec *open_encoder(int *w, int *h, int hz, int *bitrate, ANativeWindow **input)
{
    static const int limits[] = { 1 << 16, 2560, 1920, 1600, 1280, 1024, 800 };
    int longest = *w > *h ? *w : *h;

    for (size_t i = 0; i < sizeof limits / sizeof *limits; ++i) {
        float k = longest > limits[i] ? (float)limits[i] / (float)longest : 1;
        int cw = (int)((float)*w * k) & ~7, ch = (int)((float)*h * k) & ~7;
        double wanted = 0.1 * cw * ch * hz;

        if (i > 0 && longest <= limits[i])
            continue;
        *bitrate = wanted < BITRATE_MIN ? BITRATE_MIN : wanted > BITRATE_MAX ? BITRATE_MAX : (int)wanted;
        for (int level = LEVELS - 1; level >= 0; --level) {
            AMediaCodec *codec = configure_encoder(cw, ch, hz, *bitrate, level);

            if (!codec)
                continue;
            if (AMediaCodec_createInputSurface(codec, input) == AMEDIA_OK) {
                if (AMediaCodec_start(codec) == AMEDIA_OK) {
                    *w = cw;
                    *h = ch;
                    return codec;
                }
                ANativeWindow_release(*input);
            }
            AMediaCodec_delete(codec);
        }
    }
    return NULL;
}

struct answering {
    struct link *link;
    atomic_bool dead;
};

/* Responde aos pings, e é quem descobre primeiro que o receptor sumiu. */
static void *answer_pings(void *arg)
{
    struct answering *a = arg;
    struct message m;

    while (link_recv(a->link, &m)) {
        int64_t now = now_us();

        if (m.type == M_PING && !link_send(a->link, M_PONG, m.time, &now, sizeof now, NULL, 0))
            break;
    }
    atomic_store(&a->dead, true);
    shutdown(a->link->fd, SHUT_RDWR);
    return NULL;
}

/* Quando a rede aperta, cai a qualidade e não os quadros por segundo. */
static void adapt(AMediaCodec *codec, int64_t blocked, int64_t elapsed, int best, int *bitrate)
{
    int wanted = *bitrate;
    AMediaFormat *f;

    if (blocked * 5 > elapsed)
        wanted = wanted / 10 * 7;
    else if (blocked * 50 < elapsed)
        wanted += wanted / 10;
    wanted = wanted < BITRATE_MIN ? BITRATE_MIN : wanted > best ? best : wanted;
    if (wanted == *bitrate)
        return;
    *bitrate = wanted;
    f = AMediaFormat_new();
    AMediaFormat_setInt32(f, "video-bitrate", wanted);
    AMediaCodec_setParameters(codec, f);
    AMediaFormat_delete(f);
}

/* até a tela girar ou alguém parar; false: o codificador morreu */
static bool pump(AMediaCodec *codec, struct answering *a, struct serve *s, int w, int h, int bitrate)
{
    int64_t start = now_us(), blocked = 0, encode = 0;
    int frames = 0, best = bitrate;
    size_t bytes = 0;

    while (!atomic_load(&a->dead) && !atomic_load(&s->stop) && !atomic_load(&share.rotated)) {
        AMediaCodecBufferInfo info;
        ssize_t i = AMediaCodec_dequeueOutputBuffer(codec, &info, 50000);
        int64_t now = now_us();

        if (i >= 0) {
            size_t size;
            uint8_t *data = AMediaCodec_getOutputBuffer(codec, (size_t)i, &size);

            if (data && info.size > 0) {
                uint8_t head[4 + SPS_MAX] = { (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8) };
                bool config = info.flags & FLAG_CONFIG;
                size_t old, sps;

                /* se falhar, answer_pings() também cai e marca dead */
                sps = video_no_reorder(data + info.offset, (size_t)info.size, head + 4, &old);
                link_send(a->link, config ? M_CONFIG : M_FRAME, info.presentationTimeUs, head + (config ? 0 : 4),
                          sps + (config ? 4 : 0), data + info.offset + old, (size_t)info.size - old);
                if (!config) {
                    ++frames;
                    encode += now - info.presentationTimeUs;
                }
                bytes += (size_t)info.size;
                blocked += now_us() - now;
            }
            AMediaCodec_releaseOutputBuffer(codec, (size_t)i, false);
        } else if (i != AMEDIACODEC_INFO_TRY_AGAIN_LATER && i != AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED &&
                   i != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            return false;
        }
        now = now_us();
        if (now - start >= 1000000) {
            atomic_store(&share.fps, (int)(frames * INT64_C(1000000) / (now - start)));
            atomic_store(&share.kbps, (int)(bytes * 8000 / (size_t)(now - start)));
            if (frames)
                link_send(a->link, M_ENCODE, encode / frames, NULL, 0, NULL, 0);
            adapt(codec, blocked, now - start, best, &bitrate);
            start = now;
            blocked = encode = frames = 0;
            bytes = 0;
        }
    }
    return true;
}

static void stream(struct link *l, struct serve *s)
{
    JNIEnv *env = s->arg;
    struct answering a = { .link = l };
    jmethodID screen = method(env, share.service, "screen", "()[I");
    jmethodID attach = method(env, share.service, "attach", "(Landroid/view/Surface;III)V");
    jmethodID detach = method(env, share.service, "detach", "()V");
    pthread_t thread;
    bool ok = true;

    hurry();
    if (pthread_create(&thread, NULL, answer_pings, &a) != 0)
        return;
    while (ok && !atomic_load(&a.dead) && !atomic_load(&s->stop)) {
        ANativeWindow *input;
        AMediaCodec *codec;
        jintArray array;
        jobject surface;
        jint now[4];
        int bitrate;

        atomic_store(&share.rotated, false);
        array = (*env)->CallObjectMethod(env, share.service, screen);
        if (failed(env))
            break;
        (*env)->GetIntArrayRegion(env, array, 0, 4, now);
        (*env)->DeleteLocalRef(env, array);
        if (share.max_fps && now[3] > share.max_fps)
            now[3] = share.max_fps;
        video_fit(&now[0], &now[1], l->screen, share.lines);
        codec = open_encoder(&now[0], &now[1], now[3], &bitrate, &input);
        if (!codec) {
            LOG("nenhum codificador H.264 aceitou a tela");
            break;
        }
        surface = ANativeWindow_toSurface(env, input);
        (*env)->CallVoidMethod(env, share.service, attach, surface, now[0], now[1], now[2]);
        ok = !failed(env) && pump(codec, &a, s, now[0], now[1], bitrate);
        (*env)->CallVoidMethod(env, share.service, detach);
        failed(env);
        (*env)->DeleteLocalRef(env, surface);
        AMediaCodec_stop(codec);
        AMediaCodec_delete(codec);
        ANativeWindow_release(input);
    }
    shutdown(l->fd, SHUT_RDWR);
    pthread_join(thread, NULL);
}

static void *share_main(void *arg)
{
    JNIEnv *env;

    (void)arg;
    (*vm)->AttachCurrentThread(vm, &env, NULL);
    share.serve.arg = env;
    atomic_store(&share.on, true);
    if (!serve_run(&share.serve)) {
        LOG("a porta %d está ocupada", PORT);
        (*env)->CallVoidMethod(env, share.service, method(env, share.service, "stopSelf", "()V"));
        failed(env);
    }
    atomic_store(&share.on, false);
    (*vm)->DetachCurrentThread(vm);
    return NULL;
}

JNIEXPORT void JNICALL Java_dev_silvadev13_sharescreen_ShareService_start(JNIEnv *env, jobject self, jint fps,
                                                                          jint lines, jstring name)
{
    const char *text = (*env)->GetStringUTFChars(env, name, NULL);

    memset(&share, 0, sizeof share);
    snprintf(share.serve.name, sizeof share.serve.name, "%s", text);
    (*env)->ReleaseStringUTFChars(env, name, text);
    share.serve.stream = stream;
    atomic_store(&share.serve.fd, -1);
    share.max_fps = fps;
    share.lines = lines;
    share.service = (*env)->NewGlobalRef(env, self);
    share.started = pthread_create(&share.thread, NULL, share_main, NULL) == 0;
}

JNIEXPORT void JNICALL Java_dev_silvadev13_sharescreen_ShareService_stop(JNIEnv *env, jclass c)
{
    (void)c;
    if (!share.service)
        return;
    serve_stop(&share.serve);
    if (share.started)
        pthread_join(share.thread, NULL);
    share.started = false;
    (*env)->DeleteGlobalRef(env, share.service);
    share.service = NULL;
}

JNIEXPORT void JNICALL Java_dev_silvadev13_sharescreen_ShareService_rotated(JNIEnv *env, jclass c)
{
    (void)env;
    (void)c;
    atomic_store(&share.rotated, true);
}

struct sharing platform_sharing(void)
{
    return (struct sharing){ .on = atomic_load(&share.on),
                             .connected = atomic_load(&share.serve.connected),
                             .code = atomic_load(&share.serve.code),
                             .fps = atomic_load(&share.fps),
                             .kbps = atomic_load(&share.kbps) };
}

/* ---- receber ---- */

static struct play {
    struct receive receive; /* o primeiro: receive_run() devolve um ponteiro para ele */
    pthread_t thread, output;
    bool started, decoding;
    atomic_bool output_stop;
    AMediaCodec *codec;
    ANativeWindow *window;
    jobject activity;
    JNIEnv *env; /* da thread que recebe */
    char target[80], code[8];
} play;

static atomic_int play_result = -1;
static atomic_bool playing;

static void show_stats(JNIEnv *env, jmethodID on_stats, int frames, int64_t elapsed, double latency)
{
    char text[160];
    jstring s;

    receive_stats(&play.receive, text, sizeof text, frames, elapsed, latency);
    s = (*env)->NewStringUTF(env, text);
    (*env)->CallVoidMethod(env, play.activity, on_stats, s);
    (*env)->DeleteLocalRef(env, s);
    failed(env);
}

static void *show_frames(void *arg)
{
    int64_t start = now_us();
    double latency = 0;
    int frames = 0;
    JNIEnv *env;
    jmethodID on_stats;

    (void)arg;
    (*vm)->AttachCurrentThread(vm, &env, NULL);
    hurry();
    on_stats = method(env, play.activity, "onStats", "(Ljava/lang/String;)V");
    while (!atomic_load(&play.output_stop)) {
        AMediaCodecBufferInfo info;
        ssize_t i = AMediaCodec_dequeueOutputBuffer(play.codec, &info, 50000);
        int64_t now = now_us();

        if (i >= 0) {
            /* com a hora de agora, o Android descarta os que já ficaram para trás em vez de
             * mostrar um por vsync */
            AMediaCodec_releaseOutputBufferAtTime(play.codec, (size_t)i, now * 1000);
            if (atomic_load(&play.receive.timed)) {
                latency += receive_latency(&play.receive, info.presentationTimeUs);
                ++frames;
            }
        } else if (i != AMEDIACODEC_INFO_TRY_AGAIN_LATER && i != AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED &&
                   i != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            receive_stop(&play.receive);
            break;
        }
        if (now - start >= 1000000 && frames > 0) {
            show_stats(env, on_stats, frames, now - start, latency / frames);
            start = now;
            latency = frames = 0;
        }
    }
    (*vm)->DetachCurrentThread(vm);
    return NULL;
}

static void close_decoder(void)
{
    if (play.decoding) {
        atomic_store(&play.output_stop, true);
        pthread_join(play.output, NULL);
        AMediaCodec_stop(play.codec);
    }
    if (play.codec)
        AMediaCodec_delete(play.codec);
    play.codec = NULL;
    play.decoding = false;
}

static bool open_decoder(int w, int h, int level)
{
    AMediaFormat *f = AMediaFormat_new();
    media_status_t r = AMEDIA_ERROR_UNKNOWN;

    AMediaFormat_setString(f, "mime", "video/avc");
    AMediaFormat_setInt32(f, "width", w);
    AMediaFormat_setInt32(f, "height", h);
    if (level == FASTEST)
        AMediaFormat_setInt32(f, "operating-rate", 240);
    if (level >= TUNED) { /* o que um fabricante não conhece, ele ignora */
        AMediaFormat_setInt32(f, "priority", 0);
        AMediaFormat_setInt32(f, "low-latency", 1); /* Android 11 */
        AMediaFormat_setInt32(f, "vendor.qti-ext-dec-low-latency.enable", 1);
        AMediaFormat_setInt32(f, "vendor.rtc-ext-dec-low-latency.enable", 1); /* Exynos */
        AMediaFormat_setInt32(f, "vdec-lowlatency", 1); /* MediaTek, o da maioria das Fire TV */
        AMediaFormat_setInt32(f, "vendor.low-latency.enable", 1); /* Amlogic */
    }
    play.codec = AMediaCodec_createDecoderByType("video/avc");
    if (play.codec)
        r = AMediaCodec_configure(play.codec, f, play.window, NULL, 0);
    AMediaFormat_delete(f);
    if (r == AMEDIA_OK && AMediaCodec_start(play.codec) == AMEDIA_OK)
        return true;
    close_decoder();
    return false;
}

static bool decode(const uint8_t *data, size_t size, int64_t time, uint32_t flags)
{
    ssize_t i = -1;
    size_t cap;
    uint8_t *to;

    /* pular um quadro estragaria os próximos: espera por um lugar */
    while (i < 0) {
        i = AMediaCodec_dequeueInputBuffer(play.codec, 100000);
        if (atomic_load(&play.receive.stop))
            return true;
        if (i < 0 && i != AMEDIACODEC_INFO_TRY_AGAIN_LATER)
            return false;
    }
    to = AMediaCodec_getInputBuffer(play.codec, (size_t)i, &cap);
    if (!to || size > cap)
        return false;
    memcpy(to, data, size);
    return AMediaCodec_queueInputBuffer(play.codec, (size_t)i, 0, size, (uint64_t)time, flags) == AMEDIA_OK;
}

static bool on_config(struct receive *r, int w, int h, const uint8_t *data, size_t size)
{
    (void)r;
    close_decoder();
    for (int level = LEVELS - 1; !play.codec; --level)
        if (level < 0 || (!open_decoder(w, h, level) && level == 0))
            return false;
    atomic_store(&play.output_stop, false);
    play.decoding = pthread_create(&play.output, NULL, show_frames, NULL) == 0;
    (*play.env)->CallVoidMethod(play.env, play.activity, method(play.env, play.activity, "onSize", "(II)V"), w, h);
    failed(play.env);
    return play.decoding && decode(data, size, 0, FLAG_CONFIG);
}

static bool on_frame(struct receive *r, const uint8_t *data, size_t size, int64_t time)
{
    (void)r;
    return play.codec && decode(data, size, time, 0);
}

static void *play_main(void *arg)
{
    enum result r;

    (void)arg;
    (*vm)->AttachCurrentThread(vm, &play.env, NULL);
    r = receive_run(&play.receive, play.target, play.code);
    close_decoder();
    atomic_store(&play_result, r);
    atomic_store(&playing, false);
    (*play.env)->CallVoidMethod(play.env, play.activity, method(play.env, play.activity, "onEnd", "()V"));
    failed(play.env);
    (*vm)->DetachCurrentThread(vm);
    return NULL;
}

static void copy_string(JNIEnv *env, jstring from, char *to, size_t size)
{
    const char *text = (*env)->GetStringUTFChars(env, from, NULL);

    snprintf(to, size, "%s", text);
    (*env)->ReleaseStringUTFChars(env, from, text);
}

JNIEXPORT void JNICALL Java_dev_silvadev13_sharescreen_PlayerActivity_start(JNIEnv *env, jobject self,
                                                                            jobject surface, jstring target,
                                                                            jstring code, jint width, jint height)
{
    memset(&play, 0, sizeof play);
    copy_string(env, target, play.target, sizeof play.target);
    copy_string(env, code, play.code, sizeof play.code);
    play.receive.screen[0] = (uint16_t)width;
    play.receive.screen[1] = (uint16_t)height;
    play.receive.config = on_config;
    play.receive.frame = on_frame;
    atomic_store(&play.receive.fd, -1);
    play.window = ANativeWindow_fromSurface(env, surface);
    play.activity = (*env)->NewGlobalRef(env, self);
    atomic_store(&playing, true);
    play.started = pthread_create(&play.thread, NULL, play_main, NULL) == 0;
}

JNIEXPORT void JNICALL Java_dev_silvadev13_sharescreen_PlayerActivity_stop(JNIEnv *env, jclass c)
{
    (void)c;
    if (!play.activity)
        return;
    receive_stop(&play.receive);
    if (play.started)
        pthread_join(play.thread, NULL);
    play.started = false;
    ANativeWindow_release(play.window);
    (*env)->DeleteGlobalRef(env, play.activity);
    play.activity = NULL;
}

int platform_play_result(void)
{
    return atomic_exchange(&play_result, -1);
}

bool platform_is_playing(void)
{
    return atomic_load(&playing);
}

/* ---- a interface da TV, em Java ---- */

static struct discover tv;

JNIEXPORT void JNICALL Java_dev_silvadev13_sharescreen_TvActivity_search(JNIEnv *env, jclass c, jboolean on)
{
    (void)env;
    (void)c;
    if (on)
        discover_start(&tv);
    else
        discover_stop(&tv);
}

/* nome e endereço de cada um, alternados */
JNIEXPORT jobjectArray JNICALL Java_dev_silvadev13_sharescreen_TvActivity_found(JNIEnv *env, jclass c)
{
    struct found all[MAX_FOUND];
    bool ignored;
    int n = discover_copy(&tv, all, &ignored);
    jobjectArray list = (*env)->NewObjectArray(env, n * 2, (*env)->FindClass(env, "java/lang/String"), NULL);

    (void)c;
    for (int i = 0; i < n; ++i) {
        (*env)->SetObjectArrayElement(env, list, i * 2, (*env)->NewStringUTF(env, all[i].name));
        (*env)->SetObjectArrayElement(env, list, i * 2 + 1, (*env)->NewStringUTF(env, all[i].target));
    }
    return list;
}

JNIEXPORT jstring JNICALL Java_dev_silvadev13_sharescreen_TvActivity_result(JNIEnv *env, jclass c)
{
    const char *text = result_text(platform_play_result());

    (void)c;
    return text ? (*env)->NewStringUTF(env, text) : NULL;
}

/* ---- da interface para a AppActivity ---- */

/* vulkui_main() já roda ligada à JVM */
static JNIEnv *ui_env(void)
{
    JNIEnv *env;

    (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
    return env;
}

static jobject activity(VulkUIApp *app)
{
    return ((ANativeActivity *)vulkui_native_handle(app))->clazz;
}

void platform_share(VulkUIApp *app, int fps, int lines)
{
    JNIEnv *env = ui_env();

    (*env)->CallVoidMethod(env, activity(app), method(env, activity(app), "share", "(II)V"), fps, lines);
    failed(env);
}

void platform_stop_sharing(VulkUIApp *app)
{
    JNIEnv *env = ui_env();

    (*env)->CallVoidMethod(env, activity(app), method(env, activity(app), "stopSharing", "()V"));
    failed(env);
}

void platform_play(VulkUIApp *app, const char *target, const char *code)
{
    JNIEnv *env = ui_env();
    jstring t = (*env)->NewStringUTF(env, target), c = (*env)->NewStringUTF(env, code);

    (*env)->CallVoidMethod(env, activity(app),
                           method(env, activity(app), "play", "(Ljava/lang/String;Ljava/lang/String;)V"), t, c);
    failed(env);
    (*env)->DeleteLocalRef(env, t);
    (*env)->DeleteLocalRef(env, c);
}

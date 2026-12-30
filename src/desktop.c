/* SPDX-License-Identifier: GPL-3.0-only */
/* Em computadores a imagem abre em outro processo deste mesmo executável: assim ela tem a
 * thread principal e o OpenGL só para si, sem a fila de quadros da interface no caminho. */
#define GLAD_GL_IMPLEMENTATION
#include <glad/gl.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <libavcodec/avcodec.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "receive.h"

#ifndef _WIN32
#include <sys/wait.h>
#endif

#define ENV_TARGET "SHARESCREEN_TARGET"
#define ENV_CODE "SHARESCREEN_CODE"

/* ---- o processo da imagem ---- */

static struct player {
    struct receive receive; /* o primeiro */
    const char *target, *code;
    AVCodecContext *codec;
    AVPacket *packet;
    AVFrame *decoded;
    pthread_mutex_t lock; /* dos dois abaixo */
    AVFrame *latest; /* o que ainda não foi mostrado; um mais novo toma o lugar */
    bool fresh;
    atomic_int result;
    GLFWwindow *window;
    int width, height;
} player;

static bool drain(void)
{
    while (avcodec_receive_frame(player.codec, player.decoded) == 0) {
        pthread_mutex_lock(&player.lock);
        av_frame_unref(player.latest);
        av_frame_move_ref(player.latest, player.decoded);
        player.fresh = true;
        pthread_mutex_unlock(&player.lock);
        glfwPostEmptyEvent();
    }
    return true;
}

static bool on_frame(struct receive *r, const uint8_t *data, size_t size, int64_t time)
{
    (void)r;
    if (!player.codec)
        return false;
    player.packet->data = (uint8_t *)data;
    player.packet->size = (int)size;
    player.packet->pts = time;
    /* um quadro ruim não acaba com a transmissão: o próximo conserta */
    return avcodec_send_packet(player.codec, player.packet) != AVERROR(ENOMEM) && drain();
}

static bool on_config(struct receive *r, int w, int h, const uint8_t *data, size_t size)
{
    long cpus =
#ifdef _WIN32
        atoi(getenv("NUMBER_OF_PROCESSORS") ? getenv("NUMBER_OF_PROCESSORS") : "4");
#else
        sysconf(_SC_NPROCESSORS_ONLN);
#endif

    (void)w;
    (void)h;
    avcodec_free_context(&player.codec);
    player.codec = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
    if (!player.codec)
        return false;
    /* por fatia, e nunca por quadro: threads de quadro atrasam um quadro cada uma */
    player.codec->thread_type = FF_THREAD_SLICE;
    player.codec->thread_count = cpus > 8 ? 8 : cpus < 1 ? 1 : (int)cpus;
    player.codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
    player.codec->flags2 |= AV_CODEC_FLAG2_FAST;
    return avcodec_open2(player.codec, NULL, NULL) == 0 && on_frame(r, data, size, 0);
}

static void *receive_main(void *arg)
{
    (void)arg;
    atomic_store(&player.result, receive_run(&player.receive, player.target, player.code));
    glfwPostEmptyEvent();
    return NULL;
}

static GLuint shader(GLenum type, const char *text)
{
    GLuint s = glCreateShader(type);

    glShaderSource(s, 1, &text, NULL);
    glCompileShader(s);
    return s;
}

static bool open_gl(void)
{
    static const char vertex[] = "#version 120\n"
                                 "varying vec2 at;\n"
                                 "void main() {\n"
                                 "  at = gl_MultiTexCoord0.xy;\n"
                                 "  gl_Position = gl_Vertex;\n"
                                 "}\n";
    static const char fragment[] = "#version 120\n"
                                   "varying vec2 at;\n"
                                   "uniform sampler2D plane[3];\n"
                                   "uniform mat3 matrix;\n"
                                   "uniform float black;\n"
                                   "void main() {\n"
                                   "  vec3 yuv = vec3(texture2D(plane[0], at).r - black,\n"
                                   "                  texture2D(plane[1], at).r - 0.50196,\n"
                                   "                  texture2D(plane[2], at).r - 0.50196);\n"
                                   "  gl_FragColor = vec4(matrix * yuv, 1.0);\n"
                                   "}\n";
    GLuint program, textures[3];
    GLint ok;

    if (!gladLoadGL(glfwGetProcAddress) || !GLAD_GL_VERSION_2_1)
        return false;
    program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, vertex));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, fragment));
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    glUseProgram(program);
    glUniform1iv(glGetUniformLocation(program, "plane"), 3, (const GLint[]){ 0, 1, 2 });
    glGenTextures(3, textures);
    for (int i = 0; i < 3; ++i) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    return ok;
}

static void set_colors(const AVFrame *f)
{
    bool full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P;
    bool old = f->colorspace == AVCOL_SPC_BT470BG || f->colorspace == AVCOL_SPC_SMPTE170M;
    float kr = old ? 0.299f : 0.2126f, kb = old ? 0.114f : 0.0722f, kg = 1 - kr - kb;
    float y = full ? 1 : 255 / 219.f, c = full ? 1 : 255 / 224.f;
    float r = 2 * (1 - kr) * c, b = 2 * (1 - kb) * c;
    GLint program;

    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glUniform1f(glGetUniformLocation((GLuint)program, "black"), full ? 0 : 16 / 255.f);
    glUniformMatrix3fv(glGetUniformLocation((GLuint)program, "matrix"), 1, GL_FALSE,
                       (const GLfloat[]){ y, y, y, 0, -b * kb / kg, b, r, -r * kr / kg, 0 });
}

/* a janela toma a forma da tela do outro aparelho, ocupando até 85% do monitor */
static void fit_window(int w, int h)
{
    int x, y, mw, mh;
    float k;

    glfwGetMonitorWorkarea(glfwGetPrimaryMonitor(), &x, &y, &mw, &mh);
    k = fminf(1, fminf((float)mw * 0.85f / (float)w, (float)mh * 0.85f / (float)h));
    glfwSetWindowAspectRatio(player.window, w, h);
    if (!glfwGetWindowMonitor(player.window))
        glfwSetWindowSize(player.window, (int)((float)w * k), (int)((float)h * k));
}

static void upload(const AVFrame *f)
{
    bool resized = f->width != player.width || f->height != player.height;

    for (int i = 0; i < 3; ++i) {
        int w = i ? (f->width + 1) / 2 : f->width, h = i ? (f->height + 1) / 2 : f->height;

        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, f->linesize[i]);
        if (resized)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE8, w, h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, f->data[i]);
        else
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_LUMINANCE, GL_UNSIGNED_BYTE, f->data[i]);
    }
    if (resized) {
        player.width = f->width;
        player.height = f->height;
        fit_window(f->width, f->height);
    }
    set_colors(f);
}

static void draw(void)
{
    int w, h, vw, vh;

    if (!player.width)
        return;
    glfwGetFramebufferSize(player.window, &w, &h);
    vw = w;
    vh = (int)((int64_t)w * player.height / player.width);
    if (vh > h) {
        vh = h;
        vw = (int)((int64_t)h * player.width / player.height);
    }
    glViewport(0, 0, w, h);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport((w - vw) / 2, (h - vh) / 2, vw, vh);
    glBegin(GL_TRIANGLE_STRIP);
    for (int i = 0; i < 4; ++i) {
        glTexCoord2i(i & 1, i >> 1);
        glVertex2i((i & 1) * 2 - 1, 1 - (i >> 1) * 2);
    }
    glEnd();
    glfwSwapBuffers(player.window);
}

static void toggle_fullscreen(GLFWwindow *w)
{
    static int x, y, width, height;
    GLFWmonitor *m = glfwGetPrimaryMonitor();
    const GLFWvidmode *mode = glfwGetVideoMode(m);

    if (glfwGetWindowMonitor(w)) {
        glfwSetWindowMonitor(w, NULL, x, y, width, height, GLFW_DONT_CARE);
        return;
    }
    glfwGetWindowPos(w, &x, &y);
    glfwGetWindowSize(w, &width, &height);
    glfwSetWindowMonitor(w, m, 0, 0, mode->width, mode->height, mode->refreshRate);
}

static void on_key(GLFWwindow *w, int key, int scan, int action, int mods)
{
    (void)scan;
    (void)mods;
    if (action != GLFW_PRESS)
        return;
    if (key == GLFW_KEY_ESCAPE && !glfwGetWindowMonitor(w))
        glfwSetWindowShouldClose(w, GLFW_TRUE);
    else if (key == GLFW_KEY_F11 || key == GLFW_KEY_F || key == GLFW_KEY_ESCAPE)
        toggle_fullscreen(w);
}

static void on_refresh(GLFWwindow *w)
{
    (void)w;
    draw();
}

static void show_title(int frames, int64_t elapsed, double latency)
{
    char text[160], title[200];

    receive_stats(&player.receive, text, sizeof text, frames, elapsed, latency);
    snprintf(title, sizeof title, "ShareScreen · %s · F11: tela cheia", text);
    glfwSetWindowTitle(player.window, title);
    if (getenv("SHARESCREEN_LOG"))
        fprintf(stderr, "%s\n", title);
}

static void show_loop(void)
{
    AVFrame *shown = av_frame_alloc();
    int64_t start = now_us();
    double latency = 0;
    int frames = 0;

    while (shown && !glfwWindowShouldClose(player.window) && atomic_load(&player.result) < 0) {
        int64_t now;
        bool fresh;

        glfwWaitEventsTimeout(0.5);
        pthread_mutex_lock(&player.lock);
        fresh = player.fresh;
        if (fresh) {
            av_frame_unref(shown);
            av_frame_move_ref(shown, player.latest);
            player.fresh = false;
        }
        pthread_mutex_unlock(&player.lock);
        if (fresh && (shown->format == AV_PIX_FMT_YUV420P || shown->format == AV_PIX_FMT_YUVJ420P)) {
            upload(shown);
            draw();
            if (atomic_load(&player.receive.timed)) {
                latency += receive_latency(&player.receive, shown->pts);
                ++frames;
            }
        }
        now = now_us();
        if (now - start >= 1000000 && frames > 0) {
            show_title(frames, now - start, latency / frames);
            start = now;
            latency = frames = 0;
        }
    }
    av_frame_free(&shown);
}

static int player_main(void)
{
    const GLFWvidmode *mode;
    pthread_t thread;
    int result;

    player.receive.config = on_config;
    player.receive.frame = on_frame;
    atomic_store(&player.receive.fd, -1);
    atomic_store(&player.result, -1);
    pthread_mutex_init(&player.lock, NULL);
    player.packet = av_packet_alloc();
    player.decoded = av_frame_alloc();
    player.latest = av_frame_alloc();
    if (!player.packet || !player.decoded || !player.latest || !glfwInit())
        return R_DECODER;
    mode = glfwGetVideoMode(glfwGetPrimaryMonitor());
    if (mode) { /* mais que isto só daria trabalho a todos */
        player.receive.screen[0] = (uint16_t)mode->width;
        player.receive.screen[1] = (uint16_t)mode->height;
    }
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "sharescreen");
    player.window = glfwCreateWindow(480, 270, "ShareScreen · conectando…", NULL, NULL);
    if (!player.window)
        return R_DECODER;
    glfwMakeContextCurrent(player.window);
    if (!open_gl())
        return R_DECODER;
    glfwSwapInterval(0); /* esperar o vsync custaria até um quadro */
    glfwSetKeyCallback(player.window, on_key);
    glfwSetWindowRefreshCallback(player.window, on_refresh);
    glClear(GL_COLOR_BUFFER_BIT);
    glfwSwapBuffers(player.window);
    if (pthread_create(&thread, NULL, receive_main, NULL) != 0)
        return R_DECODER;
    show_loop();
    result = atomic_load(&player.result);
    receive_stop(&player.receive);
    /* sem esperar a thread: numa conexão que não responde seriam segundos */
    return result < 0 ? R_END : result;
}

/* Antes do main() do VulkUI, que é dono da thread principal. */
__attribute__((constructor)) static void become_player(void)
{
    char target[80];

#ifdef _WIN32
    WSADATA data;

    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    if (!getenv(ENV_TARGET) || !getenv(ENV_CODE))
        return;
    snprintf(target, sizeof target, "%s", getenv(ENV_TARGET));
    player.target = target;
    player.code = getenv(ENV_CODE);
    _exit(player_main());
}

/* ---- o processo da interface ---- */

static atomic_int play_result = -1;
static atomic_bool playing;

#ifdef _WIN32
static void *wait_player(void *process)
{
    DWORD code = R_DECODER;

    WaitForSingleObject(process, INFINITE);
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    atomic_store(&play_result, code < R_COUNT ? (int)code : R_DECODER);
    atomic_store(&playing, false);
    return NULL;
}

static bool start_player(const char *target, const char *code, pthread_t *thread)
{
    wchar_t path[MAX_PATH];
    STARTUPINFOW start = { .cb = sizeof start };
    PROCESS_INFORMATION process;
    bool ok;

    GetModuleFileNameW(NULL, path, MAX_PATH);
    SetEnvironmentVariableA(ENV_TARGET, target);
    SetEnvironmentVariableA(ENV_CODE, code);
    ok = CreateProcessW(path, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &start, &process);
    SetEnvironmentVariableA(ENV_TARGET, NULL);
    SetEnvironmentVariableA(ENV_CODE, NULL);
    if (!ok)
        return false;
    CloseHandle(process.hThread);
    return pthread_create(thread, NULL, wait_player, process.hProcess) == 0;
}
#else
static void *wait_player(void *arg)
{
    int status = 0;

    waitpid((pid_t)(intptr_t)arg, &status, 0);
    atomic_store(&play_result,
                 WIFEXITED(status) && WEXITSTATUS(status) < R_COUNT ? WEXITSTATUS(status) : R_DECODER);
    atomic_store(&playing, false);
    return NULL;
}

static bool start_player(const char *target, const char *code, pthread_t *thread)
{
    pid_t pid;

    setenv(ENV_TARGET, target, 1);
    setenv(ENV_CODE, code, 1);
    pid = fork();
    if (pid == 0) {
        execl("/proc/self/exe", "sharescreen", (char *)NULL);
        _exit(R_DECODER);
    }
    unsetenv(ENV_TARGET);
    unsetenv(ENV_CODE);
    return pid > 0 && pthread_create(thread, NULL, wait_player, (void *)(intptr_t)pid) == 0;
}
#endif

void platform_play(VulkUIApp *app, const char *target, const char *code)
{
    pthread_t thread;

    (void)app;
    if (atomic_exchange(&playing, true))
        return;
    if (start_player(target, code, &thread)) {
        pthread_detach(thread);
    } else {
        atomic_store(&play_result, R_DECODER);
        atomic_store(&playing, false);
    }
}

int platform_play_result(void)
{
    return atomic_exchange(&play_result, -1);
}

bool platform_is_playing(void)
{
    return atomic_load(&playing);
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* A interface, a mesma em todos os sistemas. Celulares transmitem e recebem; computadores só
 * recebem. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <vulkui/app.h>
#include <vulkui/md3.h>

#include "adb.h"
#include "discover.h"
#include "platform.h"
#include "receive.h"

enum {
    ID_NAVIGATION = 1,
    ID_BAR,
    ID_LIST,
    ID_HERO,
    ID_FPS,
    ID_LINES,
    ID_MAIN_BUTTON,
    ID_SEARCHING,
    ID_WAITING,
    ID_ADDRESS,
    ID_CONNECT,
    ID_DIALOG,
    ID_CODE,
    ID_CODE_OK,
    ID_CODE_CANCEL,
    ID_WIFI_ADDRESS,
    ID_WIFI_CODE,
    ID_WIFI_CONNECT,
    ID_SNACKBAR = 100, /* e os próximos 1000 */
    ID_DEVICE = 2000
};

enum { PAGE_SHARE, PAGE_RECEIVE };

typedef struct State {
    VulkUIApp *app;
    struct discover discover;
    int page;
    int fps; /* índice em rates */
    int lines; /* índice em sizes */
    char address[64];
    char code[8];
    bool asking;
    struct found asked;
    char message[160];
    unsigned messages;
    char wifi_address[64], wifi_code[16];
} State;

/* ---- pedaços ---- */

static void say(State *s, const char *text)
{
    snprintf(s->message, sizeof s->message, "%s", text);
    ++s->messages;
}

static void title(VulkUI *ui, VulkUIColumn *c, const char *text)
{
    /* mais longe do que veio antes do que do que é dele */
    if (c->gap > 0)
        c->y += vulkui_dp(ui, 12);
    vulkui_label(ui, VULKUI_TITLE_MEDIUM, vulkui_next(c, vulkui_dp(ui, 24)), VULKUI_LEFT,
                 vulkui_theme(ui)->on_surface, text, false);
}

static void paragraph(VulkUI *ui, VulkUIColumn *c, VulkUIFont font, const char *text)
{
    VulkUIRect r = vulkui_next(c, vulkui_paragraph_height(ui, font, c->w, text));

    vulkui_paragraph(ui, font, r.x, r.y, r.w, vulkui_theme(ui)->on_surface_variant, text);
}

static bool field(VulkUI *ui, VulkUIID id, VulkUIColumn *c, char *text, size_t size, const M3TextField *look)
{
    return m3_text_field(ui, id, vulkui_next(c, m3_text_field_height(ui, c->w, look)), text, size, look);
}

/* a página é tingida, e o que é uma lista fica mais claro sobre ela */
static bool list_item(VulkUI *ui, VulkUIID id, VulkUIColumn *c, const char *text, const M3ListItem *look)
{
    VulkUITheme page = *vulkui_theme(ui), item = page;
    bool clicked;

    item.surface = item.surface_bright;
    vulkui_set_theme(ui, &item);
    clicked = m3_list_item(ui, id, vulkui_next(c, m3_list_item_height(ui, c->w, text, look)), text, look);
    vulkui_set_theme(ui, &page);
    return clicked;
}

static VulkUIColumn panel(VulkUI *ui, VulkUIColumn *c, float height, VulkUIColor color)
{
    VulkUIRect r = vulkui_next(c, vulkui_dp(ui, height));

    vulkui_draw_rect(ui, r, vulkui_dp(ui, 28), color);
    r = vulkui_inset(r, vulkui_dp(ui, 20));
    return (VulkUIColumn){ r.x, r.y, r.w, vulkui_dp(ui, 8) };
}

static bool wide_button(VulkUI *ui, VulkUIID id, VulkUIColumn *c, const char *label, const M3Button *look)
{
    return m3_button(ui, id, vulkui_next(c, m3_button_height(ui, look->size)), label, look);
}

/* ---- transmitir ---- */

#ifdef __ANDROID__
static const int rates[] = { 30, 60, 90, 120, 0 };
static const char *const rate_names[] = { "30", "60", "90", "120", "Livre" };
static const int sizes[] = { 720, 1080, 0 };
static const char *const size_names[] = { "720p", "1080p", "Original" };

static void hero(VulkUI *ui, VulkUIColumn *c, const struct sharing *now)
{
    const VulkUITheme *t = vulkui_theme(ui);
    float on = vulkui_spring(ui, ID_HERO, 0, now->on, VULKUI_SPRING_SLOW);
    VulkUIRect r = vulkui_next(c, vulkui_dp(ui, 176));
    VulkUIRect shape = vulkui_middle(r, r.h, r.h), icon = vulkui_middle(r, vulkui_dp(ui, 64), vulkui_dp(ui, 64));
    float k = fminf(1, fmaxf(0, on));

    vulkui_draw_shape(ui, shape, VULKUI_COOKIE_9, VULKUI_SUNNY, on, on * 0.7f,
                      vulkui_mix(t->primary_fixed_dim, t->primary, k));
    vulkui_icon(ui, now->connected ? VULKUI_ICON_CHECK : VULKUI_ICON_MOBILE, icon,
                vulkui_mix(t->on_primary_fixed, t->on_primary, k));
}

static void share_idle(State *s, VulkUI *ui, VulkUIColumn *c)
{
    const M3ButtonGroup group = { .labels = rate_names,
                                  .n = 5,
                                  .on = 1u << s->fps,
                                  .connected = true,
                                  .style = M3_TONAL };
    const M3ButtonGroup resolution = { .labels = size_names,
                                       .n = 3,
                                       .on = 1u << s->lines,
                                       .connected = true,
                                       .style = M3_TONAL };
    char text[128];
    int hit;

    title(ui, c, "Quadros por segundo");
    hit = m3_button_group(ui, ID_FPS, vulkui_next(c, m3_button_height(ui, M3_SMALL)), &group);
    if (hit >= 0)
        s->fps = hit;
    if (rates[s->fps])
        snprintf(text, sizeof text, "Até %d por segundo. Uma tela que atualiza menos que isso não passa da taxa dela.",
                 rates[s->fps]);
    else
        snprintf(text, sizeof text, "Ilimitado: acompanha a taxa máxima desta tela.");
    paragraph(ui, c, VULKUI_BODY_MEDIUM, text);

    title(ui, c, "Resolução");
    hit = m3_button_group(ui, ID_LINES, vulkui_next(c, m3_button_height(ui, M3_SMALL)), &resolution);
    if (hit >= 0)
        s->lines = hit;
    paragraph(ui, c, VULKUI_BODY_MEDIUM,
              s->lines == 0 ? "O menor atraso." : "Mais nítido, com mais atraso.");
}

static void share_live(VulkUI *ui, VulkUIColumn *c, const struct sharing *now)
{
    const VulkUITheme *t = vulkui_theme(ui);
    struct iface all[8];
    int i, n = list_ifaces(all, 8);
    char text[128], rate[64];
    M3ListItem item = { .index = 0, .count = 2 };

    if (!now->connected) {
        VulkUIColumn in = panel(ui, c, 128, t->primary_container);

        vulkui_label(ui, VULKUI_LABEL_LARGE, vulkui_next(&in, vulkui_dp(ui, 20)), VULKUI_CENTER,
                     t->on_primary_container, "Digite este código no outro aparelho", false);
        snprintf(text, sizeof text, "%03u %03u", now->code / 1000, now->code % 1000);
        vulkui_label(ui, VULKUI_DISPLAY_MEDIUM, vulkui_next(&in, vulkui_dp(ui, 60)), VULKUI_CENTER,
                     t->on_primary_container, text, false);
    }

    item.icon = now->connected ? VULKUI_ICON_CHECK_CIRCLE : VULKUI_ICON_HOURGLASS_TOP;
    if (now->connected)
        snprintf(rate, sizeof rate, "%d fps · %.1f Mb/s", now->fps, now->kbps / 1000.0);
    item.supporting = now->connected ? rate : "O outro aparelho já pode se conectar";
    snprintf(text, sizeof text, "%s", now->connected ? "Transmitindo" : "Aguardando");
    c->gap = vulkui_dp(ui, 2); /* uma lista só */
    list_item(ui, 0, c, text, &item);

    item = (M3ListItem){ .index = 1, .count = 2, .icon = VULKUI_ICON_WIFI, .supporting = "Endereço deste aparelho" };
    text[0] = '\0';
    for (i = 0; i < n; ++i) {
        size_t used = strlen(text);
        char ip[INET_ADDRSTRLEN];

        inet_ntop(AF_INET, &all[i].ip, ip, sizeof ip);
        snprintf(text + used, sizeof text - used, "%s%s", i ? "\n" : "", ip);
    }
    if (n == 0) {
        snprintf(text, sizeof text, "Sem rede");
        item.supporting = "Conecte ao Wi-Fi ou use o cabo USB";
    }
    list_item(ui, 0, c, text, &item);
    c->gap = vulkui_dp(ui, 12);
}

static void share_page(State *s, VulkUI *ui, VulkUIColumn *c, const struct sharing *now, bool tall)
{
    if (tall) /* deitado, o código é que precisa do espaço */
        hero(ui, c, now);
    if (now->on)
        share_live(ui, c, now);
    else
        share_idle(s, ui, c);
}

/* a ação principal fica sempre ao alcance do polegar */
static void share_button(State *s, VulkUI *ui, VulkUIRect r, const struct sharing *now)
{
    const VulkUITheme *t = vulkui_theme(ui);

    if (now->on) {
        if (m3_button(ui, ID_MAIN_BUTTON, r, "Parar",
                      &(M3Button){ .size = M3_MEDIUM, .icon = VULKUI_ICON_STOP, .container = t->error_container,
                                   .content = t->on_error_container }))
            platform_stop_sharing(s->app);
    } else if (m3_button(ui, ID_MAIN_BUTTON, r, "Transmitir a tela",
                         &(M3Button){ .size = M3_MEDIUM, .icon = VULKUI_ICON_PLAY_ARROW })) {
        platform_share(s->app, rates[s->fps], sizes[s->lines]);
    }
}
#endif

/* ---- receber ---- */

static void play(State *s, const char *target, const char *code)
{
    s->message[0] = '\0'; /* o erro da vez passada já não importa */
    platform_play(s->app, target, code);
}

static void ask_code(State *s, VulkUI *ui, const struct found *f)
{
    s->asked = *f;
    s->asking = true;
    s->code[0] = '\0';
    vulkui_focus(ui, ID_CODE);
}

static void devices(State *s, VulkUI *ui, VulkUIColumn *c)
{
    const VulkUITheme *t = vulkui_theme(ui);
    struct found all[MAX_FOUND];
    float gap = c->gap;
    bool no_adb;
    int i, n = discover_copy(&s->discover, all, &no_adb);

    title(ui, c, "Aparelhos por perto");
    if (n == 0) {
        VulkUIColumn in = panel(ui, c, 192, t->surface_bright);
        const char *hint = "Abra o ShareScreen no celular, na mesma rede ou no cabo USB, e toque em Transmitir a tela.";

        m3_loading(ui, ID_SEARCHING, vulkui_middle(vulkui_next(&in, vulkui_dp(ui, 48)), vulkui_dp(ui, 48),
                                                   vulkui_dp(ui, 48)),
                   M3_INDETERMINATE, false);
        vulkui_label(ui, VULKUI_TITLE_MEDIUM, vulkui_next(&in, vulkui_dp(ui, 24)), VULKUI_CENTER, t->on_surface,
                     "Procurando", false);
        vulkui_paragraph(ui, VULKUI_BODY_MEDIUM, in.x, in.y, in.w, t->on_surface_variant, hint);
    }
    c->gap = vulkui_dp(ui, 2);
    for (i = 0; i < n; ++i) {
        const struct found *f = &all[i];
        bool adb = f->seen == 0, network = strchr(f->target, '.') != NULL || strstr(f->target, "_adb") != NULL;
        M3ListItem item = { .index = i,
                            .count = n,
                            .icon = VULKUI_ICON_MOBILE,
                            .trailing_icon = VULKUI_ICON_CHEVRON_RIGHT,
                            .disabled = platform_is_playing() };

        if (!f->ready)
            item.supporting = "Autorize a depuração na tela do celular";
        else if (!adb)
            item.supporting = f->target;
        else
            item.supporting = network ? "Depuração por Wi-Fi" : "Cabo USB";
        if (list_item(ui, ID_DEVICE + (VulkUIID)i, c, f->name, &item) && f->ready) {
            if (adb)
                play(s, f->target, "");
            else
                ask_code(s, ui, f);
        }
    }
    c->y += n > 0 ? gap - c->gap : 0;
    c->gap = gap;
    if (no_adb) {
        c->y += vulkui_dp(ui, 4);
        paragraph(ui, c, VULKUI_BODY_SMALL,
                  "Para usar o cabo USB ou a depuração por Wi-Fi, instale o adb (Android platform-tools) ou "
                  "coloque-o na pasta do ShareScreen.");
    }
}

static bool is_address(const char *text)
{
    struct in_addr ignored;

    return inet_pton(AF_INET, text, &ignored) == 1;
}

static void by_address(State *s, VulkUI *ui, VulkUIColumn *c)
{
    struct found f = { .ready = true };

    title(ui, c, "Pelo endereço");
    field(ui, ID_ADDRESS, c, s->address, sizeof s->address,
          &(M3TextField){ .outlined = true,
                          .label = "Endereço IP",
                          .placeholder = "192.168.0.10",
                          .supporting = "Aparece no aparelho que está transmitindo",
                          .input = VULKUI_INPUT_CODE });
    if (wide_button(ui, ID_CONNECT, c, "Conectar",
                    &(M3Button){ .style = M3_TONAL,
                                 .disabled = !is_address(s->address) || platform_is_playing() })) {
        snprintf(f.name, sizeof f.name, "%s", s->address);
        snprintf(f.target, sizeof f.target, "%s", s->address);
        ask_code(s, ui, &f);
    }
}

#ifndef __ANDROID__
/* Trava a interface enquanto o adb responde, e é por isso que roda à parte. */
static struct wifi_job {
    char address[64], code[16], message[160];
    atomic_int state; /* 0: nada; 1: rodando; 2: terminou */
    bool ok;
} wifi_job;

static void *run_wifi_job(void *arg)
{
    struct wifi_job *j = arg;

    j->ok = adb_wifi(j->address, j->code, j->message, sizeof j->message);
    atomic_store(&j->state, 2);
    return NULL;
}

static void by_debugging(State *s, VulkUI *ui, VulkUIColumn *c)
{
    bool pairing = s->wifi_code[0] != '\0';
    pthread_t thread;

    if (atomic_load(&wifi_job.state) == 2) {
        atomic_store(&wifi_job.state, 0);
        if (wifi_job.ok && wifi_job.code[0]) {
            say(s, "Pareado. Agora conecte com o endereço da tela principal da Depuração por Wi-Fi.");
            s->wifi_code[0] = s->wifi_address[0] = '\0';
        } else {
            say(s, wifi_job.ok ? "Conectado pela depuração por Wi-Fi" : wifi_job.message);
        }
    }
    title(ui, c, "Depuração por Wi-Fi");
    field(ui, ID_WIFI_ADDRESS, c, s->wifi_address, sizeof s->wifi_address,
          &(M3TextField){ .outlined = true,
                          .label = "Endereço IP e porta",
                          .placeholder = "192.168.0.10:41234",
                          .supporting = "Em Opções do desenvolvedor, Depuração por Wi-Fi",
                          .input = VULKUI_INPUT_CODE });
    field(ui, ID_WIFI_CODE, c, s->wifi_code, sizeof s->wifi_code,
          &(M3TextField){ .outlined = true,
                          .label = "Código de pareamento",
                          .supporting = "Só na primeira vez",
                          .input = VULKUI_INPUT_CODE });
    if (wide_button(ui, ID_WIFI_CONNECT, c, pairing ? "Parear" : "Conectar",
                    &(M3Button){ .style = M3_TONAL,
                                 .disabled = !strchr(s->wifi_address, ':') || atomic_load(&wifi_job.state) != 0 })) {
        snprintf(wifi_job.address, sizeof wifi_job.address, "%s", s->wifi_address);
        snprintf(wifi_job.code, sizeof wifi_job.code, "%s", s->wifi_code);
        atomic_store(&wifi_job.state, 1);
        if (pthread_create(&thread, NULL, run_wifi_job, &wifi_job) == 0)
            pthread_detach(thread);
        else
            atomic_store(&wifi_job.state, 0);
    }
}
#endif

static void receive_page(State *s, VulkUI *ui, VulkUIColumn *c)
{
    /* com espaço, o que se usa sempre à esquerda e o que se configura à direita */
    float between = vulkui_dp(ui, 32);
    bool two = c->w >= vulkui_dp(ui, 720);
    VulkUIColumn other = *c;

    if (two) {
        c->w = other.w = (c->w - between) / 2;
        other.x += c->w + between;
    }
    devices(s, ui, c);
    if (!two)
        other = *c;
    by_address(s, ui, &other);
#ifndef __ANDROID__
    by_debugging(s, ui, &other);
#endif
    c->y = fmaxf(c->y, other.y);
}

static void code_dialog(State *s, VulkUI *ui)
{
    const M3TextField look = { .outlined = true,
                               .label = "Código",
                               .supporting = "Os 6 números que aparecem nele",
                               .input = VULKUI_INPUT_CODE };
    float width = vulkui_dp(ui, 312), line = vulkui_dp(ui, 32), button = m3_button_height(ui, M3_SMALL);
    float gap = vulkui_dp(ui, 16);
    VulkUIRect r;
    VulkUIColumn c;
    char digits[8] = "";
    int n = 0;
    bool changed, go;

    if (!s->asking)
        return;
    if (!vulkui_modal_begin(ui, ID_DIALOG, VULKUI_DIALOG, width,
                            line + 2 * gap + m3_text_field_height(ui, width, &look) + button, &r)) {
        s->asking = false;
        return;
    }
    c = (VulkUIColumn){ r.x, r.y, r.w, gap };
    vulkui_text_fit(ui, VULKUI_HEADLINE_SMALL, c.x, c.y + vulkui_dp(ui, 24), c.w, vulkui_theme(ui)->on_surface,
                    s->asked.name, false);
    c.y += line + gap;
    changed = field(ui, ID_CODE, &c, s->code, sizeof s->code, &look);
    for (const char *p = s->code; *p; ++p) /* aceita "123 456" */
        if (*p >= '0' && *p <= '9')
            digits[n++] = *p;
    r = vulkui_next(&c, button);
    go = m3_button(ui, ID_CODE_OK, vulkui_split(r, 1, 2, vulkui_dp(ui, 8)), "Conectar",
                   &(M3Button){ .disabled = n != 6 }) ||
         (changed && n == 6); /* completar o código já basta */
    if (m3_button(ui, ID_CODE_CANCEL, vulkui_split(r, 0, 2, vulkui_dp(ui, 8)), "Cancelar",
                  &(M3Button){ .style = M3_TEXT }))
        s->asking = false;
    vulkui_modal_end(ui);
    if (go) {
        s->asking = false;
        vulkui_focus(ui, 0);
        play(s, s->asked.target, digits);
    }
}

/* ---- em volta ---- */

static void check_result(State *s)
{
    const char *text = result_text(platform_play_result());

    if (text)
        say(s, text);
}

static void draw(State *s, VulkUI *ui)
{
    const VulkUIFrame *f = vulkui_current_frame(ui);
    VulkUITheme theme = vulkui_theme_from_color(f->dark, 0x8A2BE2, VULKUI_VIBRANT);
    VulkUIRect area = { 0, 0, f->width, 0 }, page;
    bool typing = f->inset_keyboard > f->inset_bottom;
    float bottom = typing ? f->inset_keyboard : f->inset_bottom, widest, side;
    M3AppBar bar = { .style = M3_BAR_SMALL, .list = ID_LIST };
    VulkUIColumn list;
#ifdef __ANDROID__
    static const M3Item pages[] = { { .label = "Transmitir", .icon = VULKUI_ICON_MOBILE },
                                    { .label = "Receber", .icon = VULKUI_ICON_DOWNLOAD } };
    struct sharing now = platform_sharing();
    bool wide = f->width >= vulkui_dp(ui, 600);
    float action = 0;
    int hit = -1;
#endif

    theme.background = theme.surface = theme.surface_container;
    vulkui_set_theme(ui, &theme);
#ifdef __ANDROID__
    if (wide)
        area.x = m3_navigation_rail_width(ui, ID_NAVIGATION, pages, 2, NULL);
    else if (!typing)
        bottom = m3_navigation_bar_height(ui, NULL);
    if (s->page == PAGE_SHARE)
        action = m3_button_height(ui, M3_MEDIUM) + 2 * vulkui_dp(ui, 16);
#endif
    area.w = f->width - area.x;
    area.h = f->height - bottom;

    page = m3_app_bar_page(ui, area, &bar);
    widest = vulkui_dp(ui, s->page == PAGE_SHARE ? 480 : 1040);
    side = fmaxf(vulkui_dp(ui, 16), (page.w - widest) / 2);
    page.x += side;
    page.w -= 2 * side;
#ifdef __ANDROID__
    page.h -= action;
#endif
    list = vulkui_scroll_begin(ui, ID_LIST, page, vulkui_dp(ui, 12));
    list.y += m3_app_bar_space(ui, &bar);
#ifdef __ANDROID__
    if (s->page == PAGE_SHARE)
        share_page(s, ui, &list, &now, f->height >= vulkui_dp(ui, 480));
    else
#endif
        receive_page(s, ui, &list);
    list.y += vulkui_dp(ui, 16);
    vulkui_scroll_end(ui, ID_LIST, &list);
    /* o título começa na mesma linha que o conteúdo */
    m3_app_bar(ui, ID_BAR, (VulkUIRect){ page.x - vulkui_dp(ui, 16), area.y, page.w + 2 * vulkui_dp(ui, 16), area.h },
               "ShareScreen", &bar);

#ifdef __ANDROID__
    if (s->page == PAGE_SHARE)
        share_button(s, ui, (VulkUIRect){ page.x, page.y + page.h + vulkui_dp(ui, 16), page.w,
                                          m3_button_height(ui, M3_MEDIUM) }, &now);
    page = (VulkUIRect){ 0, 0, f->width, f->height };
    if (wide)
        hit = m3_navigation_rail(ui, ID_NAVIGATION, page, pages, 2, s->page, NULL);
    else if (!typing)
        hit = m3_navigation_bar(ui, ID_NAVIGATION, page, pages, 2, s->page, NULL);
    if (hit >= 0 && hit != s->page) {
        s->page = hit;
        vulkui_scroll_to(ui, ID_LIST, 0);
    }
    area.h -= action;
#endif
    check_result(s);
    code_dialog(s, ui);
    if (s->message[0] && m3_snackbar(ui, ID_SNACKBAR + s->messages % 2 * 500, area, s->message,
                                     &(M3Snackbar){ .seconds = 6 }) != M3_WAITING)
        s->message[0] = '\0';

    atomic_store(&s->discover.paused, s->page != PAGE_RECEIVE || vulkui_is_leaving(s->app));
    /* o que muda sozinho: aparelhos, estado da transmissão e do reprodutor */
    vulkui_animate_after(ui, 0.5f);
}

int vulkui_main(VulkUIApp *app)
{
    State s = { .app = app, .fps = 4, .page = PAGE_RECEIVE };
    VulkUI *ui = vulkui_open(app, &(VulkUIAppConfig){ .title = "ShareScreen", .width = 960, .height = 720 });

#ifdef __ANDROID__
    s.page = PAGE_SHARE;
#endif
    if (!ui || !discover_start(&s.discover))
        return 1;
    while (vulkui_next_frame(app))
        draw(&s, ui);
    discover_stop(&s.discover);
    return 0;
}

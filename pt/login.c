/*
 * Native AES console login for ptOS.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later.
 */
#define AES_LEGACY_API
#include <gem.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <mint/mintbind.h>
#include <mint/osbind.h>

#include "accounts.h"
#include "shutdown.h"
#include "../bios/boot_logo.h"


extern const char version[];

#define FORM_TOP_PADDING 4

enum menu_item { MENU_ROOT, MENU_BAR_BOX, MENU_TITLES, MENU_DESK, MENU_SYSTEM,
                 MENU_LIST, MENU_DESK_BOX, MENU_SYSTEM_BOX, MENU_REBOOT, MENU_SHUTDOWN,
                 MENU_COUNT };
enum form_item { FORM_ROOT, FORM_LOGO, FORM_LABEL1, FORM_FIELD1, FORM_LABEL2,
                 FORM_FIELD2, FORM_SUBMIT, FORM_CANCEL, FORM_VERSION };

struct greeter {
    OBJECT desktop;
    OBJECT menu[MENU_COUNT];
    short window, cw, ch;
    GRECT work;
    int show_logo;
    unsigned short logo_words[sizeof boot_logo / 2];
};

struct field {
    char *value;
    size_t capacity;
    int secret;
};

static int open_greeter(struct greeter *ui)
{
    GRECT screen, work, border;
    short cw, ch, password_bottom, footer_y;
    size_t i;
    /* AES reserves the first dropdown for Desk accessories. Leave that
     * slot hidden so both power actions are ordinary System menu items. */
    OBJECT menu[MENU_COUNT] = {
        { -1, 1, 5, G_IBOX, 0, 0, {0}, 0, 0, 0, 0 },
        {  5, 2, 2, G_BOX, 0, 0, {.index = 0x1170}, 0, 0, 0, 0 },
        {  1, 3, 4, G_IBOX, 0, 0, {0}, 0, 0, 0, 0 },
        {  4,-1,-1, G_TITLE, HIDETREE, DISABLED, {.free_string = ""}, 0, 0, 0, 0 },
        {  2,-1,-1, G_TITLE, 0, 0, {.free_string = " System "}, 0, 0, 0, 0 },
        {  0, 6, 7, G_IBOX, HIDETREE, 0, {0}, 0, 0, 0, 0 },
        {  7,-1,-1, G_BOX, HIDETREE, 0, {.index = 0x1170}, 0, 0, 0, 0 },
        {  5, 8, 9, G_BOX, 0, 0, {.index = 0xff1170}, 0, 0, 0, 0 },
        {  9,-1,-1, G_STRING, 0, 0, {.free_string = " Reboot "}, 0, 0, 0, 0 },
        {  7,-1,-1, G_STRING, LASTOB, 0, {.free_string = " Shutdown "}, 0, 0, 0, 0 }
    };
    /* Match EmuDesk's default colour desktop. */
    OBJECT desktop = { -1,-1,-1, G_BOX, LASTOB, 0,
                       {.index = (BLACK << 12) | (BLACK << 8) | (IP_4PATT << 4) | GREEN},
                       0, 0, 0, 0 };

    if (graf_handle(&cw, &ch, NULL, NULL) <= 0 || cw <= 0 || ch <= 0 ||
        !wind_get_grect(0, WF_WORKXYWH, &screen))
        return 0;
    ui->cw = cw;
    ui->ch = ch;
    menu[MENU_BAR_BOX].ob_width = screen.g_w;
    menu[MENU_TITLES].ob_width = menu[MENU_SYSTEM].ob_width = 8 * cw;
    menu[MENU_BAR_BOX].ob_height = menu[MENU_TITLES].ob_height =
        menu[MENU_SYSTEM].ob_height = ch + 3;
    menu[MENU_SYSTEM_BOX].ob_y = ch + 3;
    menu[MENU_SYSTEM_BOX].ob_width = menu[MENU_REBOOT].ob_width =
        menu[MENU_SHUTDOWN].ob_width = 11 * cw;
    menu[MENU_SYSTEM_BOX].ob_height = 2 * ch;
    menu[MENU_REBOOT].ob_height = menu[MENU_SHUTDOWN].ob_height = ch;
    menu[MENU_SHUTDOWN].ob_y = ch;
    memcpy(ui->menu, menu, sizeof menu);
    if (!menu_bar(ui->menu, MENU_INSTALL) || !wind_get_grect(0, WF_WORKXYWH, &screen))
        return 0;

    desktop.ob_width = screen.g_w;
    desktop.ob_height = screen.g_y + screen.g_h;
    ui->desktop = desktop;
    if (!wind_set_ptr(0, WF_NEWDESK, &ui->desktop))
        return 0;

    work.g_w = 36 * cw;
    password_bottom = 5 * ch + 2 + ch + 4;
    footer_y = FORM_TOP_PADDING + password_bottom + (11 * ch - password_bottom) / 2;
    work.g_h = footer_y + 2 * ch;
    ui->show_logo = screen.g_w >= work.g_w + BOOT_LOGO_WIDTH_BYTES * 8 + 4 * cw &&
                    screen.g_h >= work.g_h + 2 * ch && work.g_h >= FORM_TOP_PADDING + BOOT_LOGO_HEIGHT + ch;
    if (ui->show_logo) {
        work.g_w += BOOT_LOGO_WIDTH_BYTES * 8 + 2 * cw;
        /* The shared boot bitmap stores MSB-first bytes. AES uses native words. */
        for (i = 0; i < sizeof ui->logo_words / sizeof ui->logo_words[0]; ++i)
            ui->logo_words[i] = (boot_logo[i * 2] << 8) | boot_logo[i * 2 + 1];
    }
    work.g_x = screen.g_x + (screen.g_w - work.g_w) / 2;
    work.g_y = screen.g_y + (screen.g_h - work.g_h) / 2;
    if (!wind_calc_grect(WC_BORDER, NAME, &work, &border) ||
        border.g_x < screen.g_x || border.g_y < screen.g_y ||
        border.g_x + border.g_w > screen.g_x + screen.g_w ||
        border.g_y + border.g_h > screen.g_y + screen.g_h)
        return 0;
    ui->window = wind_create_grect(NAME, &border);
    /* NAME already gives the AES title FL3DACT. Let the hollow white
     * colour word pick up the system 3D fill instead of the title pattern. */
    return ui->window > 0 && wind_set_str(ui->window, WF_NAME, "pt/login") &&
           wind_set(ui->window, WF_COLOR, W_NAME, 0x1100, 0x1100, 0) &&
           wind_open_grect(ui->window, &border) && wind_get_grect(ui->window, WF_WORKXYWH, &ui->work);
}

/* A zero mask paints the full tree. Editing only damages the changed fields. */
static int paint_form(const struct greeter *ui, OBJECT *tree, unsigned fields)
{
    AES_WINDOW_SCOPE scope = {0};
    const GRECT *work = &ui->work;
    int drawn = 1;

    if (!mt_wind_draw_begin(ui->window, &scope, &aes_global))
        return 0;
    if (!fields)
        drawn = objc_draw(tree, FORM_ROOT, 1, work->g_x, work->g_y, work->g_w, work->g_h);
    if (fields & 1)
        drawn &= objc_draw(tree, FORM_FIELD1, 0, work->g_x, work->g_y, work->g_w, work->g_h);
    if (fields & 2)
        drawn &= objc_draw(tree, FORM_FIELD2, 0, work->g_x, work->g_y, work->g_w, work->g_h);
    return mt_wind_draw_end(&scope, &aes_global) && drawn;
}

static void field_display(const struct field *field, char text[33], int active)
{
    size_t length = strlen(field->value);
    size_t visible = length < 30 ? length : 30;

    if (field->secret)
        memset(text, '*', visible);
    else
        memcpy(text, field->value + length - visible, visible);
    if (active)
        text[visible++] = '_';
    text[visible] = 0;
}

/* The object tree receives only display strings. Password contents stay in
 * the caller's private buffers, away from AES drawing and menu messages. */
static int login_form(struct greeter *ui, const char *label1, const char *label2,
                      const char *submit, struct field fields[2])
{
    char display[2][33];
    char build[64];
    TEDINFO edit1 = {.te_ptext = display[0], .te_font = IBM, .te_color = 0x1170,
                     .te_thickness = 1, .te_txtlen = sizeof display[0]};
    TEDINFO edit2 = edit1;
    TEDINFO build_info = {.te_ptext = build, .te_font = SMALL, .te_just = TE_LEFT,
                          .te_color = 0x1100, .te_txtlen = sizeof build};
    BITBLK logo = {ui->logo_words, BOOT_LOGO_WIDTH_BYTES, BOOT_LOGO_HEIGHT, 0, 0, BLACK};
    short cw = ui->cw, ch = ui->ch, active = 0;
    short left = 2 * cw + (ui->show_logo ? BOOT_LOGO_WIDTH_BYTES * 8 + 2 * cw : 0);
    short footer_y = ui->work.g_h - 2 * ch, footer_height = ch + 3;
    short submit_x = ui->show_logo ? left : ui->work.g_w - 23 * cw;
    short cancel_x = ui->show_logo ? left + 21 * cw : ui->work.g_w - 9 * cw;
    short cancel_width = (ui->show_logo ? 11 : 8) * cw;
    int repaint_all = 1;
    unsigned repaint_fields = 0;
    OBJECT tree[] = {
        {-1, 1, 8, G_BOX, FL3DBAK, 0, {.index = 0x1100}, ui->work.g_x, ui->work.g_y, ui->work.g_w, ui->work.g_h},
        { 2,-1,-1, G_IMAGE, 0, 0, {.bitblk = &logo}, cw, FORM_TOP_PADDING,
          BOOT_LOGO_WIDTH_BYTES * 8, BOOT_LOGO_HEIGHT},
        { 3,-1,-1, G_STRING, 0, 0, {.free_string = (char *)label1}, left, FORM_TOP_PADDING + ch, 32*cw, ch},
        { 4,-1,-1, G_BOXTEXT, FL3DIND, 0, {.tedinfo = &edit1}, left, FORM_TOP_PADDING + 2*ch+2, 32*cw, ch+4},
        { 5,-1,-1, G_STRING, 0, 0, {.free_string = (char *)label2}, left, FORM_TOP_PADDING + 4*ch, 32*cw, ch},
        { 6,-1,-1, G_BOXTEXT, FL3DIND, 0, {.tedinfo = &edit2}, left, FORM_TOP_PADDING + 5*ch+2, 32*cw, ch+4},
        { 7,-1,-1, G_BUTTON, SELECTABLE|DEFAULT|EXIT|FL3DACT, 0, {.free_string = (char *)submit}, submit_x, footer_y, 13*cw, footer_height},
        { 8,-1,-1, G_BUTTON, SELECTABLE|EXIT|FL3DACT, 0, {.free_string = "Cancel"}, cancel_x, footer_y, cancel_width, footer_height},
        { 0,-1,-1, G_TEXT, LASTOB, 0, {.tedinfo = &build_info}, cw, ui->work.g_h - ch, ui->work.g_w - 2*cw, ch}
    };

    if (!ui->show_logo)
        tree[FORM_LOGO].ob_flags = HIDETREE;
    edit2.te_ptext = display[1];
    snprintf(build, sizeof build, "ptOS %s", version);
    /* The SMALL icon font uses six-pixel cells. Keep long build IDs
     * within the window when the logo column is omitted. */
    if ((size_t)(tree[FORM_VERSION].ob_width / 6) < strlen(build))
        build[tree[FORM_VERSION].ob_width / 6] = 0;
    fields[0].value[0] = fields[1].value[0] = 0;
    for (;;) {
        short message[8], mx, my, key, event;
        short previous = active;
        int edited = 0;

        if (repaint_all || repaint_fields) {
            field_display(&fields[0], display[0], active == 0);
            field_display(&fields[1], display[1], active == 1);
            if (!paint_form(ui, tree, repaint_all ? 0 : repaint_fields))
                return 0;
        }
        repaint_all = 0;
        repaint_fields = 0;
        event = evnt_multi(MU_MESAG | MU_KEYBD | MU_BUTTON, 1, 1, 1,
                           0, 0, 0, 0, 0, 0, 0, 0, 0, 0, message, 0,
                           &mx, &my, NULL, NULL, &key, NULL);
        if (event <= 0)
            return 0;
        if ((event & MU_MESAG) && message[0] == WM_REDRAW && message[3] == ui->window)
            repaint_all = 1;
        if ((event & MU_MESAG) && message[0] == MN_SELECTED) {
            menu_tnormal(ui->menu, message[3], 1);
            if (message[4] == MENU_REBOOT || message[4] == MENU_SHUTDOWN) {
                Shutdown(message[4] == MENU_REBOOT ? SHUT_BOOT : SHUT_POWER);
                form_alert(1, "[3][The system power command failed.][OK]");
            }
        }
        if (event & MU_BUTTON) {
            short item = objc_find(tree, FORM_ROOT, 1, mx, my);
            if (item == FORM_SUBMIT || item == FORM_CANCEL) {
                evnt_button(1, 1, 0, NULL, NULL, NULL, NULL);
                return item == FORM_SUBMIT;
            }
            if (item == FORM_FIELD1 || item == FORM_FIELD2)
                active = item == FORM_FIELD2;
        }
        if (event & MU_KEYBD) {
            size_t length = strlen(fields[active].value);

            key &= 255;
            if (key == '\r')
                return 1;
            if (key == 27)
                return 0;
            if (key == '\t') {
                active ^= 1;
            } else if (key == '\b' && length) {
                fields[active].value[length - 1] = 0;
                edited = 1;
            } else if (key >= 32 && key != 127 && length < fields[active].capacity - 1) {
                fields[active].value[length] = (char)key;
                fields[active].value[length + 1] = 0;
                edited = 1;
            }
        }
        if (active != previous)
            repaint_fields = 3;
        else if (edited)
            repaint_fields = 1U << active;
    }
}

static int update_password(struct greeter *ui, const struct login_paths *paths, const char *name,
                           const char *old_password, long today)
{
    char password[LOGIN_PASSWORD_SIZE], confirm[LOGIN_PASSWORD_SIZE];
    struct field fields[] = {{password, sizeof password, 1}, {confirm, sizeof confirm, 1}};
    int success = 0;

    while (login_form(ui, "New password", "Confirm password", "Set password", fields)) {
        if (strcmp(password, confirm)) {
            form_alert(1, "[1][Passwords do not match.][OK]");
        } else if (strlen(password) < 15 || !strcmp(password, old_password)) {
            form_alert(1, "[1][Choose a different password|with at least 15 characters.][OK]");
        } else {
            success = login_change_password(paths, name, old_password, password, today);
            if (!success)
                form_alert(1, "[3][Could not update etc/shadow.|Check etc/login.key and disk access.][OK]");
            break;
        }
        login_clear(password, sizeof password);
        login_clear(confirm, sizeof confirm);
    }
    login_clear(password, sizeof password);
    login_clear(confirm, sizeof confirm);
    return success;
}

static void start_desktop(char drive, const char *name, const struct login_account *account)
{
    char desktop[] = "A:\\EMUDESK.PRG";
    char path[] = "PATH=A:\\";
    char home[sizeof "HOME=" + LOGIN_HOME_SIZE];
    char user[sizeof "USER=" + LOGIN_NAME_SIZE];
    char logname[sizeof "LOGNAME=" + LOGIN_NAME_SIZE];
    char *argv[] = {desktop, NULL};
    char *env[] = {home, user, logname, path, NULL};

    desktop[0] = drive;
    path[5] = drive;
    snprintf(home, sizeof home, "HOME=%s", account->home);
    snprintf(user, sizeof user, "USER=%s", name);
    snprintf(logname, sizeof logname, "LOGNAME=%s", name);

    /* Each setter updates real, effective and saved IDs. A failure after a
     * partial transition terminates this process; there is no privileged retry. */
    if (Psetgroups(0, NULL) != 0 || Psetgid(account->gid) != account->gid ||
        Psetuid(account->uid) != account->uid ||
        Pgetuid() != account->uid || Pgeteuid() != account->uid ||
        Pgetgid() != account->gid || Pgetegid() != account->gid || Pgetgroups(0, NULL) != 0) {
        fputs("pt/login: credential transition failed\n", stderr);
        return;
    }
    Pumask(022);
    if (chdir(account->home) < 0) {
        fputs("pt/login: cannot enter home directory\n", stderr);
        return;
    }
    execve(desktop, argv, env);
    fprintf(stderr, "pt/login: cannot start EmuDesk (error %d)\n", errno);
}

int main(int argc, char **argv)
{
    struct login_paths paths;
    struct login_account account;
    char name[LOGIN_NAME_SIZE], password[LOGIN_PASSWORD_SIZE];
    struct field fields[] = {{name, sizeof name, 0}, {password, sizeof password, 1}};
    struct greeter ui = {0};
    char drive;
    int authenticated = 0;

    /* The boot launcher runs the greeter as root on the selected volume. */
    if (Pgetuid() != 0 || Pgeteuid() != 0 ||
        argc != 1 || strlen(argv[0]) < 3 || argv[0][0] < 'A' || argv[0][0] > 'Z' ||
        strcmp(argv[0] + 1, ":\\LOGIN.APP"))
        return 1;
    Pumask(077);
    drive = argv[0][0];
    login_paths_init(&paths, drive);
    if (appl_init() < 0)
        return 1;
    if (mt_graf_surface_handle(&aes_global) <= 0)
        goto done;
    graf_mouse(ARROW, NULL);

    if (!open_greeter(&ui))
        goto done;

    while (login_form(&ui, "User name", "Password", "Sign in", fields)) {
        time_t now = time(NULL);
        long today = now > 0 ? (long)(now / 86400) : -1;
        enum login_result result = login_authenticate(&paths, name, password, today, &account);
        if (result == LOGIN_OK) {
            authenticated = !account.change_required || update_password(&ui, &paths, name, password, today);
            login_clear(password, sizeof password);
            if (authenticated)
                break;
        } else {
            login_clear(password, sizeof password);
            if (result == LOGIN_DATABASE_ERROR) {
                form_alert(1, "[3][Cannot use etc/passwd or etc/shadow.|Check the files and system clock.][OK]");
                break;
            }
            evnt_timer(1000);
            form_alert(1, "[1][Login failed.][OK]");
        }
    }
done:
    login_clear(password, sizeof password);
    if (appl_exit() && authenticated)
        start_desktop(drive, name, &account);
    return 1;
}

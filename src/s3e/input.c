/* s3ePointer, s3eKeyboard, s3eAccelerometer.
 *
 * The game only imports the callback-registration side of s3ePointer, so
 * touches are delivered as events: each s3eDeviceYield samples the
 * platform and calls the registered callbacks for every change.
 *
 * s3ePointerCallback: 0 BUTTON_EVENT, 1 MOTION_EVENT, 2 TOUCH_EVENT,
 * 3 TOUCH_MOTION_EVENT. Event structs as in s3ePointer.h.
 *
 * The game's fight controls are on-screen only, so physical controls are
 * turned into virtual touches (ids from VPAD_ID) on those controls: the
 * left stick / d-pad drags the joystick, face buttons hold the attack
 * buttons, L and R dash. Positions are read from <data>/controls.txt, which is written
 * with the defaults on first run so they can be tuned without a rebuild.
 */
#include "s3e/s3e_internal.h"
#include "platform/platform.h"

#include <stdio.h>
#include <string.h>

typedef struct { int32_t button, pressed, x, y; } s3ePointerEvent;
typedef struct { int32_t x, y; } s3ePointerMotionEvent;
typedef struct { uint32_t id, pressed; int32_t x, y; } s3ePointerTouchEvent;
typedef struct { uint32_t id; int32_t x, y; } s3ePointerTouchMotionEvent;
typedef struct { int32_t key, pressed; } s3eKeyboardEvent;

static struct { s3eCallback fn; void *ud; } s_ptr_cb[4], s_key_cb[2];
static sf_input s_prev;
static uint8_t s_keys[256];   /* no Vita button is a key any more: all zero */

static void fire(s3eCallback fn, void *ud, void *ev)
{
    if (fn)
        fn(ev, ud);
}

static int find_touch(const sf_input *in, int id)
{
    int i;
    for (i = 0; i < in->touch_count; i++)
        if (in->touch[i].id == id)
            return i;
    return -1;
}

/* --- virtual touches ------------------------------------------------------ */

#define VPAD_ID 200
#define CONTROLS_VERSION 6
#define CONTROLS_COMPATIBLE 2   /* older files had punch and kick swapped */
#define CONTROLS_RANGED_FIXED 5 /* older files had guessed ranged and magic */

/* Cross kicks, circle punches, square throws the ranged weapon, triangle
 * casts magic. punch, kick and the joystick are measured from the tutorial
 * dojo's HUD on the harness, at the Large controller scale that patches.c
 * forces. ranged and magic follow from the game's layout (0x4a417cfc, see
 * docs/RE_NOTES.md): 35 left and 117 up from kick and punch, in panel
 * units of 0.935 screen points. pause is an estimate. */
enum { V_PUNCH, V_KICK, V_RANGED, V_MAGIC, V_PAUSE, V_NBUTTONS };
static struct { const char *name; uint32_t btn; int x, y; } s_vbtn[V_NBUTTONS] = {
    { "punch",  SF_BTN_CIRCLE,   883, 385 },
    { "kick",   SF_BTN_CROSS,    800, 467 },
    { "ranged", SF_BTN_SQUARE,   767, 358 },
    { "magic",  SF_BTN_TRIANGLE, 850, 275 },
    { "pause",  SF_BTN_START,    480,  40 },
};
static int s_joy_x = 137, s_joy_y = 405, s_joy_r = 65, s_deadzone = 40;

/* L and R dash left and right. The game dashes on a double tap of the
 * joystick, so for four phases the stick is taken over: let go, tap, let
 * go, tap. Afterwards the stick is the player's again, so a stick still
 * held that way keeps moving. */
#define DASH_PHASE_US 70000
static int s_dash_dir;          /* -1 left, 1 right, 0 none */
static uint64_t s_dash_start;
static int32_t s_last_x, s_last_y;
static int s_touch_controls;   /* draw the on-screen fight controls */
static int s_cheats = 1;       /* cheats panel and unlimited energy (patches.c) */
static int s_remove_online = 1; /* no online pop-ups (quests.c) */

static void ensure_controls(void);

int sf_touch_controls_shown(void)
{
    ensure_controls();
    return s_touch_controls;
}

int sf_option_cheats(void)
{
    ensure_controls();
    return s_cheats;
}

int sf_option_remove_online(void)
{
    ensure_controls();
    return s_remove_online;
}

static void controls_path(char *path, size_t n)
{
    snprintf(path, n, "%s/controls.txt", sf_data_dir);
}

static void save_controls(void)
{
    char path[300];
    FILE *f;
    int i;

    controls_path(path, sizeof(path));
    if (!(f = fopen(path, "w")))
        return;
    fprintf(f, "# Shadow Fight 2 controls: screen points (960x544) the Vita\n"
               "# buttons press. Delete this file to restore the defaults.\n"
               "version = %d\n"
               "# 1 shows the on-screen fight controls, 0 hides them (the magic\n"
               "# and ranged meters stay). SELECT toggles it at any time.\n"
               "touch_controls = %d\n"
               "# 1 turns the cheats on at the next launch: unlimited energy, and a\n"
               "# button in the shop to a panel with coins, gems and a progress reset.\n"
               "cheats = %d\n"
               "# 1 stops the pop-ups that need the internet (from the next launch):\n"
               "# offers, ads, Facebook, rate us, news, raid invitations.\n"
               "remove_online = %d\n"
               "# joystick = centre x, centre y, drag radius, stick deadzone (0-127)\n"
               "joystick = %d %d %d %d\n",
            CONTROLS_VERSION, s_touch_controls, s_cheats, s_remove_online, s_joy_x, s_joy_y, s_joy_r, s_deadzone);
    for (i = 0; i < V_NBUTTONS; i++)
        fprintf(f, "%s = %d %d\n", s_vbtn[i].name, s_vbtn[i].x, s_vbtn[i].y);
    fclose(f);
}

/* Reads controls.txt. A missing file, or one with the version 1 layout, is
 * replaced with the defaults; a compatible older one keeps its values and
 * is rewritten with the options added since. */
static void load_controls(void)
{
    char path[300], line[128], name[32];
    FILE *f;
    int i, x, y, version = 0;

    controls_path(path, sizeof(path));
    if ((f = fopen(path, "r"))) {
        while (fgets(line, sizeof(line), f))
            if (sscanf(line, " version = %d", &x) == 1)
                version = x;
        rewind(f);
    }
    if (!f || version < CONTROLS_COMPATIBLE) {
        if (f)
            fclose(f);
        save_controls();
        LOGI("controls: wrote defaults to %s", path);
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        int r, dz;
        if (line[0] == '#')
            continue;
        if (sscanf(line, " touch_controls = %d", &x) == 1) {
            s_touch_controls = x != 0;
            continue;
        }
        /* Before version 4 cheats were off unless asked for. */
        if (sscanf(line, " cheats = %d", &x) == 1) {
            if (version >= 4)
                s_cheats = x != 0;
            continue;
        }
        if (sscanf(line, " remove_online = %d", &x) == 1) {
            s_remove_online = x != 0;
            continue;
        }
        if (sscanf(line, " joystick = %d %d %d %d", &x, &y, &r, &dz) == 4) {
            s_joy_x = x; s_joy_y = y; s_joy_r = r; s_deadzone = dz;
            continue;
        }
        if (sscanf(line, " %31[a-z_] = %d %d", name, &x, &y) == 3)
            for (i = 0; i < V_NBUTTONS; i++)
                if (!strcmp(name, s_vbtn[i].name) &&
                    !(version < CONTROLS_RANGED_FIXED && (i == V_RANGED || i == V_MAGIC))) {
                    s_vbtn[i].x = x;
                    s_vbtn[i].y = y;
                }
    }
    fclose(f);
    if (version < CONTROLS_VERSION)
        save_controls();
    LOGI("controls: loaded %s (touch controls %s%s)", path, s_touch_controls ? "shown" : "hidden",
         s_cheats ? ", cheats" : "");
}

/* Loaded on first use: s3eFileOpen asks whether to hide the controls'
 * textures before the first input poll. */
static void ensure_controls(void)
{
    static int loaded;
    if (!loaded) {
        loaded = 1;
        load_controls();
    }
}

static void add_touch(sf_input *in, int id, int x, int y)
{
    if (in->touch_count < SF_MAX_TOUCH) {
        in->touch[in->touch_count].id = id;
        in->touch[in->touch_count].x = x;
        in->touch[in->touch_count].y = y;
        in->touch_count++;
    }
}

/* The joystick touch goes down at the centre and is then dragged, so the
 * game sees a press followed by motion, as from a finger. */
extern void sc_toggle_fps(void);

#include <psp2/vshbridge.h>
static int sc_is_pstv(void)
{
    static int v = -1;
    if (v < 0) v = (vshSblAimgrIsDolce() != 0);
    return v;
}

static void add_virtual_touches(sf_input *in)
{
    uint32_t b = in->buttons;
    if ((b & SF_BTN_LEFT)  || in->lx < -s_deadzone) add_touch(in, 100,  65, 375);
    if ((b & SF_BTN_RIGHT) || in->lx >  s_deadzone) add_touch(in, 101, 165, 375);
    if (b & (SF_BTN_DOWN | SF_BTN_CIRCLE)) add_touch(in, 104, 495, 520);
    if (b & SF_BTN_CROSS) add_touch(in, 102, 895, 365);
    if (b & SF_BTN_START) add_touch(in, 103, 905,  52);
}

void sf_input_poll(void)
{
    sf_input in;
    int i;

    memset(&in, 0, sizeof(in));
    ensure_controls();
    sf_plat_input(&in);
    /* Remap Vita incrementing touch IDs (0..127) to Marmalade slots (0..9) */
    {
        static int s_slot_hw[10] = { -1,-1,-1,-1,-1,-1,-1,-1,-1,-1 };
        int used[10] = {0}, out_n = 0;
        for (i = 0; i < in.touch_count && i < 10; i++) {
            int hw = in.touch[i].id, sl = -1, k;
            for (k = 0; k < 10; k++) if (s_slot_hw[k] == hw) { sl = k; break; }
            if (sl < 0)
                for (k = 0; k < 10; k++) if (s_slot_hw[k] < 0) { sl = k; s_slot_hw[k] = hw; break; }
            if (sl >= 0) {
                used[sl] = 1;
                in.touch[out_n] = in.touch[i];
                in.touch[out_n].id = sl;
                out_n++;
            }
        }
        for (i = 0; i < 10; i++) if (!used[i]) s_slot_hw[i] = -1;
        in.touch_count = out_n;
    }
    /* Allow PS TV system touch pointer (L3/R3) in touch-only menus */
    extern void sc_ime_poll(void); sc_ime_poll();

    /* touch releases */
    for (i = 0; i < s_prev.touch_count; i++) {
        if (find_touch(&in, s_prev.touch[i].id) < 0) {
            s3ePointerTouchEvent ev = { (uint32_t)s_prev.touch[i].id, 0,
                                        s_prev.touch[i].x, s_prev.touch[i].y };
            s_last_x = ev.x; s_last_y = ev.y;
            LOGI("TOUCH_UP id=%u (%d,%d) cb2=%p", (unsigned)ev.id, (int)ev.x, (int)ev.y, (void *)s_ptr_cb[2].fn);
            s3ePointerEvent bev = { 1, 0, ev.x, ev.y };
            fire(s_ptr_cb[2].fn, s_ptr_cb[2].ud, &ev);
            if (s_prev.touch[i].id == 0)
                fire(s_ptr_cb[0].fn, s_ptr_cb[0].ud, &bev);
        }
    }
    /* presses and moves */
    for (i = 0; i < in.touch_count; i++) {
        int j = find_touch(&s_prev, in.touch[i].id);
        if (j < 0) {
            /* TOUCH_LOG removed to prevent I/O stutter on rapid taps */
            s3ePointerTouchEvent ev = { (uint32_t)in.touch[i].id, 1, in.touch[i].x, in.touch[i].y };
            s_last_x = ev.x; s_last_y = ev.y;
            LOGI("TOUCH_DN id=%u (%d,%d) cb2=%p", (unsigned)ev.id, (int)ev.x, (int)ev.y, (void *)s_ptr_cb[2].fn);
            s3ePointerEvent bev = { 1, 1, ev.x, ev.y };
            fire(s_ptr_cb[2].fn, s_ptr_cb[2].ud, &ev);
            if (in.touch[i].id == 0)
                fire(s_ptr_cb[0].fn, s_ptr_cb[0].ud, &bev);
        } else if (s_prev.touch[j].x != in.touch[i].x || s_prev.touch[j].y != in.touch[i].y) {
            s3ePointerTouchMotionEvent ev = { (uint32_t)in.touch[i].id, in.touch[i].x, in.touch[i].y };
            s_last_x = ev.x; s_last_y = ev.y;
            s3ePointerMotionEvent mev = { ev.x, ev.y };
            fire(s_ptr_cb[3].fn, s_ptr_cb[3].ud, &ev);
            if (in.touch[i].id == 0)
                fire(s_ptr_cb[1].fn, s_ptr_cb[1].ud, &mev);
        }
    }

    s_prev = in;
}

static int32_t sf_s3ePointerRegister(uint32_t id, s3eCallback fn, void *ud)
{
    LOGI("s3ePointerRegister(%u)", (unsigned)id);
    if (id >= 4)
        return S3E_RESULT_ERROR;
    s_ptr_cb[id].fn = fn;
    s_ptr_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3ePointerUnRegister(uint32_t id, s3eCallback fn)
{
    LOGI("s3ePointerUnRegister(%u, %p)", (unsigned)id, (void *)fn);
    if (id < 4 && s_ptr_cb[id].fn == fn)
        s_ptr_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3ePointerGetX(void) { return s_last_x; }
static int32_t sf_s3ePointerGetY(void) { return s_last_y; }
static int32_t sf_s3ePointerUpdate(void) { return S3E_RESULT_SUCCESS; }

/* s3ePointerProperty (libs3e_android.so): 0 AVAILABLE = 1, 1 = 0,
 * 2/3 TYPE/STYLUS_TYPE = 2 (touch), 4 MULTI_TOUCH_AVAILABLE. */
static int32_t sf_s3ePointerGetInt(uint32_t prop)
{
    switch (prop) {
    case 0: return 1;
    case 1: return 0;
    case 2: case 3: return 2;
    case 4: return 1;
    default:
        LOGI("s3ePointerGetInt(%u) -> 0", (unsigned)prop);
        return 0;
    }
}

static int32_t sf_s3ePointerSetInt(uint32_t prop, int32_t v) { return S3E_RESULT_SUCCESS; }

static int32_t sf_s3eKeyboardRegister(uint32_t id, s3eCallback fn, void *ud)
{
    if (id >= 2)
        return S3E_RESULT_ERROR;
    s_key_cb[id].fn = fn;
    s_key_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eKeyboardUnRegister(uint32_t id, s3eCallback fn)
{
    if (id < 2 && s_key_cb[id].fn == fn)
        s_key_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static int32_t sf_s3eKeyboardUpdate(void) { return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eKeyboardGetState(int32_t key) { return key >= 0 && key < 256 ? s_keys[key] : 0; }

#include <psp2/ime_dialog.h>
#include <psp2/common_dialog.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>

static int sc_ime_active = 0;
int sc_ime_is_active(void) { return sc_ime_active; }
static uint16_t sc_ime_buf[64];
static uint16_t sc_ime_title[] = { 'N','a','m','e', 0 };
static uint16_t sc_ime_init[]  = { 0 };

static void sc_ime_open(void)
{
    SceImeDialogParam param;
    if (sc_ime_active) return;
    sceImeDialogParamInit(&param);
    param.supportedLanguages = 0;
    param.languagesForced = SCE_FALSE;
    param.type = SCE_IME_TYPE_DEFAULT;
    param.option = 0;
    param.title = sc_ime_title;
    param.maxTextLength = 16;
    param.initialText = sc_ime_init;
    param.inputTextBuffer = sc_ime_buf;
    memset(sc_ime_buf, 0, sizeof(sc_ime_buf));
    if (sceImeDialogInit(&param) >= 0) {
        sc_ime_active = 1;
        LOGI("IME: opened");
    } else {
        LOGW("IME: sceImeDialogInit failed");
    }
}

void sc_ime_poll(void)
{
    SceCommonDialogStatus st;
    if (!sc_ime_active) return;
    st = sceImeDialogGetStatus();
    if (st == SCE_COMMON_DIALOG_STATUS_FINISHED) {
        SceImeDialogResult res;
        memset(&res, 0, sizeof(res));
        sceImeDialogGetResult(&res);
        if (res.button == SCE_IME_DIALOG_BUTTON_ENTER) {
            int i;
            if (s_key_cb[1].fn) {
                s3eKeyboardEvent ev;
                LOGI("IME: cb0=%p cb1=%p", (void*)s_key_cb[0].fn, (void*)s_key_cb[1].fn);
                if (s_key_cb[0].fn) {
                    for (i = 0; i < 16; i++) {
                        ev.key = 3; ev.pressed = 1; s_key_cb[0].fn(&ev, s_key_cb[0].ud);
                        ev.pressed = 0; s_key_cb[0].fn(&ev, s_key_cb[0].ud);
                    }
                }
                for (i = 0; i < 16 && sc_ime_buf[i]; i++) {
                    ev.key = (int32_t)sc_ime_buf[i];
                    ev.pressed = 1;
                    s_key_cb[1].fn(&ev, s_key_cb[1].ud);
                }
                ev.key = 13; ev.pressed = 1;
                s_key_cb[1].fn(&ev, s_key_cb[1].ud);
            }
            LOGI("IME: submitted");
        }
        sceImeDialogTerm();
        sc_ime_active = 0;
    }
}

static int32_t sf_s3eKeyboardSetInt(uint32_t prop, int32_t v) { LOGI("KeyboardSetInt(%u, %d)", prop, v); if (v) sc_ime_open(); return S3E_RESULT_SUCCESS; }

/* No motion sensor on a PSTV and tilt makes no sense for a fighting game:
 * report the accelerometer as unavailable. */
static int32_t sf_s3eAccelerometerStart(void) { return S3E_RESULT_ERROR; }
static int32_t sf_s3eAccelerometerStop(void) { return S3E_RESULT_SUCCESS; }
static int32_t sf_s3eAccelerometerGetX(void) { return 0; }
static int32_t sf_s3eAccelerometerGetY(void) { return 0; }
static int32_t sf_s3eAccelerometerGetZ(void) { return -1000; }

const sf_export sf_exports_input[] = {
    { "s3ePointerRegister", (void *)sf_s3ePointerRegister },
    { "s3ePointerUnRegister", (void *)sf_s3ePointerUnRegister },
    { "s3ePointerUpdate", (void *)sf_s3ePointerUpdate },
    { "s3ePointerGetInt", (void *)sf_s3ePointerGetInt },
    { "s3ePointerSetInt", (void *)sf_s3ePointerSetInt },
    { "s3ePointerGetX", (void *)sf_s3ePointerGetX },
    { "s3ePointerGetY", (void *)sf_s3ePointerGetY },
    { "s3eKeyboardRegister", (void *)sf_s3eKeyboardRegister },
    { "s3eKeyboardUnRegister", (void *)sf_s3eKeyboardUnRegister },
    { "s3eKeyboardUpdate", (void *)sf_s3eKeyboardUpdate },
    { "s3eKeyboardGetState", (void *)sf_s3eKeyboardGetState },
    { "s3eKeyboardSetInt", (void *)sf_s3eKeyboardSetInt },
    { "s3eAccelerometerStart", (void *)sf_s3eAccelerometerStart },
    { "s3eAccelerometerStop", (void *)sf_s3eAccelerometerStop },
    { "s3eAccelerometerGetX", (void *)sf_s3eAccelerometerGetX },
    { "s3eAccelerometerGetY", (void *)sf_s3eAccelerometerGetY },
    { "s3eAccelerometerGetZ", (void *)sf_s3eAccelerometerGetZ },
    { NULL, NULL }
};

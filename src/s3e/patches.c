/* Patches to the game's code, applied after loading and before the entry
 * point runs. Each patch checks that the word it replaces is still the
 * expected original instruction, so a different game build is left alone
 * instead of being corrupted.
 */
#include "s3e/game.h"
#include "loader/s3e_loader.h"
#include "platform/platform.h"

typedef struct {
    const char *name;
    uint32_t link;       /* link-time address of the instruction */
    uint32_t orig, patched;
} sf_patch;

/* Always applied: fixes for running offline on the Vita.
 *
 * pack check: the boot pack attacher (0x4a69ece0) MD5s every attached pack
 * through 1 KB freads (0x4a1fa6fc) to compare with its Hash attribute,
 * ~320 MB on every launch. Calling the string copy (0x4a004084, same
 * (out, in) shape) instead compares the pack's path, which packs.c writes
 * as the Hash. */
static const sf_patch s_always[] = {
    { "pack check", 0x4a69f028, 0xebed6db3 /* bl 0x4a1fa6fc */, 0xebe59415 /* bl 0x4a004084 */ },
};

/* remove_online (controls.txt, the default): quests.c edits the quest
 * scripts, which are RSA-signed (.sha). FUN_4a6a3af4(path, data, len)
 * verifies a signature for the protected loader (0x4a6a4134), which
 * refuses the file when it returns 0; it now returns 1. The .hash check
 * after it stays, and quests.c answers it. */
static const sf_patch s_remove_online[] = {
    { "quest signatures", 0x4a6a3af4, 0xe92d4ff0 /* push {r4-r11, lr} */, 0xe3a00001 /* mov r0, #1 */ },
    { "quest signatures", 0x4a6a3af8, 0xe1a04000 /* mov r4, r0 */, 0xe12fff1e /* bx lr */ },
};

/* cheats (controls.txt "cheats = 1", the default).
 *
 * shop cheats: the shop's constructor (0x4a65fc28) copies the debug flag
 * (accessor 0x4a1c805c) into its own byte +0x134, and only builds its
 * "Hanger" button to the cheats panel (0x4a656444) when that is set. The
 * flag itself stays off: it is what draws the fps and timing text and the
 * other screens' debug buttons. cheats.c restyles the panel.
 *
 * unlimited energy: the user's flag +0x2a8, set when the Unlimited_Energy
 * item is bought (0x4a285fa4), read through 0x4a285f9c. */
static const sf_patch s_cheats[] = {
    { "shop cheats", 0x4a65fd58, 0xe5d02000 /* ldrb r2, [r0] */, 0xe3a02001 /* mov r2, #1 */ },
    { "unlimited energy", 0x4a285f9c, 0xe5d002a8 /* ldrb r0, [r0, #0x2a8] */, 0xe3a00001 /* mov r0, #1 */ },
};

static void apply(const sf_s3e_module *mod, const sf_patch *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        uint32_t *at = (uint32_t *)(mod->base + (p[i].link - mod->hdr.base));
        if (*at != p[i].orig) {
            LOGW("patch %s: %#x holds %#x, not %#x; skipped", p[i].name,
                 (unsigned)p[i].link, (unsigned)*at, (unsigned)p[i].orig);
            continue;
        }
        sf_plat_write_text(at, &p[i].patched, sizeof(uint32_t));
        sf_plat_flush(at, sizeof(uint32_t));
        LOGI("patch %s applied at %#x", p[i].name, (unsigned)p[i].link);
    }
}

void sf_apply_patches(const sf_s3e_module *mod)
{
    sf_game_init(mod);
    apply(mod, s_always, sizeof(s_always) / sizeof(s_always[0]));
    sf_ui_install(mod);
    sf_packs_install_unlocks();
    sf_hashes_install();
    sf_prof_install();
    if (sf_option_remove_online())
        apply(mod, s_remove_online, sizeof(s_remove_online) / sizeof(s_remove_online[0]));
    if (sf_option_cheats()) {
        apply(mod, s_cheats, sizeof(s_cheats) / sizeof(s_cheats[0]));
        sf_cheats_install(mod);
    }
}

volatile uint32_t sc_qguard_hits = 0;
volatile uint32_t sc_qguard_last_r5 = 0;
volatile uint32_t sc_qguard_last_r4 = 0;
static uint8_t *sc_game_base = 0;
static uint32_t sc_qguard_reported = 0;

__attribute__((target("arm"), naked))
static void sc_queue_guard(void)
{
    __asm__ volatile(
        "cmp   r5, #0x81000000\n"
        "bcc   1f\n"
        "cmp   r5, #0x99000000\n"
        "bcs   1f\n"
        "tst   r5, #3\n"
        "bne   1f\n"
        "ldr   r3, [r5, #4]\n"
        "cmp   r3, #7\n"
        "bhi   1f\n"
        "bne   0f\n"
        "ldr   r2, [r5]\n"
        "cmp   r2, #0x81000000\n"
        "bcc   1f\n"
        "cmp   r2, #0x99000000\n"
        "bcs   1f\n"
        "0:\n"
        "cmp   r3, #7\n"
        "ldr   pc, [pc, #-4]\n"
        ".word 0x980515e4\n"
        "1:\n"
        "ldr   r2, 2f\n"
        "ldr   r3, [r2]\n"
        "add   r3, r3, #1\n"
        "str   r3, [r2]\n"
        "ldr   r2, 3f\n"
        "str   r5, [r2]\n"
        "ldr   r2, 4f\n"
        "str   r4, [r2]\n"
        "ldr   r3, [r4, #0x8c]\n"
        "ldr   r2, [r4, #0x90]\n"
        "tst   r3, #3\n"
        "bne   5f\n"
        "cmp   r3, r2\n"
        "bcc   5f\n"
        "push  {r1}\n"
        "ldr   r1, [r4, #0x94]\n"
        "cmp   r3, r1\n"
        "pop   {r1}\n"
        "bcs   5f\n"
        "b     6f\n"
        "5:\n"
        "cmp   r2, #0x81000000\n"
        "bcc   6f\n"
        "cmp   r2, #0x99000000\n"
        "bcs   6f\n"
        "tst   r2, #3\n"
        "bne   6f\n"
        "mov   r3, r2\n"
        "str   r3, [r4, #0x8c]\n"
        "6:\n"
        "str   r3, [r4, #0x7c]\n"
        "ldr   r3, [r4, #0x90]\n"
        "str   r3, [r4, #0x80]\n"
        "ldr   r3, [r4, #0x94]\n"
        "str   r3, [r4, #0x84]\n"
        "ldr   r3, [r4, #0x98]\n"
        "str   r3, [r4, #0x88]\n"
        "ldr   pc, [pc, #-4]\n"
        ".word 0x98051674\n"
        "2: .word sc_qguard_hits\n"
        "3: .word sc_qguard_last_r5\n"
        "4: .word sc_qguard_last_r4\n"
    );
}

void sc_apply_fps_patch(int fps)
{
    uint32_t *a1, *a2, v1, v2;
    if (!sc_game_base) return;
    a1 = (uint32_t *)(sc_game_base + 0x3b9d0);
    a2 = (uint32_t *)(sc_game_base + 0x3b9e8);
    v1 = (fps == 60) ? 0xe2866010u : 0xe2866021u; /* add r6, r6, #16 vs #33 */
    v2 = (fps == 60) ? 0x0350000fu : 0x03500020u; /* cmpeq r0, #15 vs #32 */
    if ((*a1 == 0xe2866021u || *a1 == 0xe2866010u) && (*a2 == 0x03500020u || *a2 == 0x0350000fu)) {
        sf_plat_write_text(a1, &v1, 4); sf_plat_flush(a1, 4);
        sf_plat_write_text(a2, &v2, 4); sf_plat_flush(a2, 4);
        LOGI("sc_fps_patch: set %d FPS", fps);
    } else {
        LOGW("sc_fps_patch: unexpected words %#x / %#x", (unsigned)*a1, (unsigned)*a2);
    }
}

void sc_qguard_poll(void)
{
    uint32_t h = sc_qguard_hits;
    if (h != sc_qguard_reported) {
        sc_qguard_reported = h;
        uint32_t *q = (uint32_t *)sc_qguard_last_r4;
        if (q && (uintptr_t)q >= 0x81000000u && (uintptr_t)q < 0x99000000u && !((uintptr_t)q & 3u)) {
            LOGW("sc_qguard: #%u bad r5=%#x r4=%p start=[%#x %#x %#x %#x] end=[%#x %#x %#x %#x]",
                 (unsigned)h, (unsigned)sc_qguard_last_r5, (void *)q,
                 (unsigned)q[0x7c/4], (unsigned)q[0x80/4], (unsigned)q[0x84/4], (unsigned)q[0x88/4],
                 (unsigned)q[0x8c/4], (unsigned)q[0x90/4], (unsigned)q[0x94/4], (unsigned)q[0x98/4]);
        } else {
            LOGW("sc_qguard: prevented crash #%u (bad r5=%#x r4=%#x)",
                 (unsigned)h, (unsigned)sc_qguard_last_r5, (unsigned)sc_qguard_last_r4);
        }
    }
}

extern int sc_get_target_fps(void);

void sc_apply_patches(const sf_s3e_module *mod)
{
    uint32_t *at = (uint32_t *)(mod->base + 0x515dc);
    sc_game_base = (uint8_t *)mod->base;
    if (mod->base == 0x98000000u && at[0] == 0xe5953004u && at[1] == 0xe3530007u) {
        uint32_t jmp[2] = { 0xe51ff004u, (uint32_t)sc_queue_guard };
        sf_plat_write_text(at, jmp, 8);
        sf_plat_flush(at, 8);
        LOGI("sc_qguard: installed at 0x980515dc -> %p", (void *)sc_queue_guard);
    } else {
        LOGW("sc_qguard: skipped (base=%p w0=%#x w1=%#x)", (void *)mod->base, (unsigned)at[0], (unsigned)at[1]);
    }
    sc_apply_fps_patch(sc_get_target_fps());
}

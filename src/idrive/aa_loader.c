// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
/* libNbtAndroidAuto.so: the small loader iDrive loads from Plugins/NbtAndroidAuto (user 2026-12-06).
 *
 * The plugin and everything it starts live in two slots, NbtAndroidAutoRT/slot-a and slot-b, each a complete set:
 * the real plugin libNbtAndroidAutoMain.so, its XML and texts, boot.sh and the programs. The file NbtAndroidAutoRT/slot
 * ("a" or "b") says which one to use. At each start of iDrive this loader:
 *   1. loads nothing when a USB stick with disable_aacp.txt is in the car (below), or NbtAndroidAutoRT/disabled is there;
 *   2. takes the selected slot when it is valid, else the other one when that is valid, else nothing. Valid: the real
 *      plugin is there and the slot has no "unproven" mark, or the mark is this loader's own with fewer than TRIES
 *      starts counted. The mark is set here before the real plugin is loaded, with its counter (unproven-starts, the
 *      starts that did not run 2 minutes), and removed by the plugin after 2 minutes of running, by a clean shutdown of
 *      iDrive (the plugin's destroy(), which a crash never reaches) and by nbt_reset before a reboot of ours.
 *      Only until the slot has run 2 minutes once (valinet f30401f, 2026-12-11): then the real plugin leaves the file
 *      "proven" in the slot, and neither mark nor counter is set here any more, so a later start cut short (the head
 *      unit woken by a door and asleep again within 2 minutes) is never taken for a crash. The installer removes
 *      "proven" with a new version: it proves itself again.
 *      wescoding wes7/wes8 (a customer's car 2026-12-10, "adormece o nbt, some o CarPlay"): until then, a slot is given
 *      up only after TRIES starts in a row that did not get to 2 minutes (a crash loop, about 40 s a boot, still stops
 *      after 3 boots), so a new version whose first start is cut short is not lost either. The installer sets the
 *      mark (touch, no counter) while it writes a slot: a mark newer than its counter, or without one, is the
 *      installer's (or an older loader's), and such a slot is never started. A fallback does not change the slot
 *      file: About shows it, and choosing a slot (About, the installer) clears its mark;
 *   3. links /fs/ram3/nbt-aa-slot to the slot (a process manager link, in RAM, as boot.sh's link for natp), which the
 *      manifest's XML, texts and images paths go through: BMW's PluginApp reads them in the real plugin's create();
 *   4. writes /fs/ram3/nbt-aa-slot-info (running=, selected=) for the installer and nbt_reset;
 *   5. loads the real plugin as iDrive loads plugins (dlopen RTLD_NOW | RTLD_LOCAL, libCoreFramework's
 *      DynamicLibrary::load) and passes create() and destroy() on to it.
 * When nothing is loaded, create() returns no app.
 *
 * The stick (user 2026-12-06): a file disable_aacp.txt at the root of a USB stick (/fs/usb0, where a stick appeared in
 * the car; /fs/usb1 for a second one), whatever its content, overrides everything else: nothing is loaded at this
 * start. The file is only looked for, never opened, and nothing is written about it: the first start without the stick
 * is as before. CAR-INPUT(usb-stick): whether the car has mounted the stick by the time iDrive creates the plugin
 * (docs/CAR_INPUTS.md).
 *
 * Built without any library (no NEEDED entry, no start files, scripts/build_qnx.py): the functions below come from the
 * libc.so.3 iDrive itself runs on, which the real plugin's version does not change. No constructors, no allocation,
 * no errno; C only. Every other function is local.
 */
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <sys/pathmgr.h>
#include <sys/stat.h>

#define RT "/var/opt/hmi/data/rw/NbtAndroidAutoRT/"
#define LINK "/fs/ram3/nbt-aa-slot"
#define INFO "/fs/ram3/nbt-aa-slot-info"
#define MAIN "libNbtAndroidAutoMain.so"
#define MARK "unproven"
#define COUNT "unproven-starts"                                     /* wes7: the loader's counter beside its mark */
#define TRIES 3                                                      /* wes7: starts without 2 minutes before a slot is dropped */
#define PROVEN "proven"                                              /* valinet f30401f: ran 2 minutes once - no mark */
#define STICK "disable_aacp.txt"

/* as aa_entry_plugin.cpp's PluginAppInfo (20 bytes): the symbol iDrive looks up */
struct PluginAppInfo {
    unsigned short major, minor;
    const char *name, *vendor;
    void *(*create)(void *, const char *, const void *, const void *);
    void (*destroy)(void *);
};

static const struct PluginAppInfo *g_real;

static int length(const char *s) { int n = 0; while (s[n]) ++n; return n; }
static char *put(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }
/* RT "slot-x/" name */
static void slotPath(char *out, char slot, const char *name)
{
    char *p = put(out, RT "slot-");
    *p++ = slot; *p++ = '/';
    put(p, name);
}
static int exists(const char *path) { return access(path, F_OK) == 0; }
static int readSmall(const char *path, char *buf, int size)
{
    int fd = open(path, O_RDONLY), n;
    if (fd < 0) return -1;
    n = read(fd, buf, size - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return n;
}
/* replaced in one step: path.tmp, then rename */
static void writeFile(const char *path, const char *data)
{
    char tmp[128];
    int fd, n = length(data), ok;
    put(put(tmp, path), ".tmp");
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    ok = write(fd, data, n) == n;
    close(fd);
    if (ok) rename(tmp, path); else unlink(tmp);
}
static char other(char slot) { return slot == 'a' ? 'b' : 'a'; }
static char selected(void)
{
    char buf[16];
    int i, n = readSmall(RT "slot", buf, sizeof(buf));
    for (i = 0; i < n; ++i) {
        if (buf[i] == 'b' || buf[i] == 'B') return 'b';
        if (buf[i] == 'a' || buf[i] == 'A') return 'a';
    }
    return 'a';
}
/* the starts of this slot that did not run 2 minutes: 0 without a mark; TRIES (never start it) for a mark that is not
   this loader's own (no counter, or a counter older than the mark: the installer touched it) */
static int starts(char slot)
{
    char p[128], buf[8];
    struct stat mark, count;
    slotPath(p, slot, MARK);
    if (stat(p, &mark) != 0) return 0;
    slotPath(p, slot, COUNT);
    if (stat(p, &count) != 0 || count.st_mtime < mark.st_mtime) return TRIES;
    if (readSmall(p, buf, sizeof(buf)) < 1 || buf[0] < '1' || buf[0] > '9') return TRIES;
    return buf[0] - '0';
}
static int valid(char slot)
{
    char p[128];
    slotPath(p, slot, MAIN);
    if (!exists(p)) return 0;
    return starts(slot) < TRIES;
}

static void info(char running, char sel)
{
    char text[48], *p = put(text, "running=");
    if (running) { *p++ = running; *p = 0; } else p = put(p, sel ? "none" : "disabled");
    p = put(p, "\nselected=");
    if (sel) { *p++ = sel; *p = 0; } else p = put(p, "none");
    put(p, "\n");
    writeFile(INFO, text);
}

static void *create(void *dispatcher, const char *name, const void *parameters, const void *configuration)
{
    char path[128], sel, run, count[3];
    void *library;
    if (exists("/fs/usb0/" STICK) || exists("/fs/usb1/" STICK) || exists(RT "disabled")) { info(0, 0); return 0; }
    sel = selected();
    run = valid(sel) ? sel : valid(other(sel)) ? other(sel) : 0;
    info(run, sel);
    if (!run) return 0;
    slotPath(path, run, "");
    path[length(path) - 1] = 0;                                            /* the folder, without its slash */
    pathmgr_unlink(LINK);
    if (pathmgr_symlink(path, LINK) != 0) return 0;
    slotPath(path, run, PROVEN);
    if (!exists(path)) {                                                   /* not proven yet: mark + counter (wes7) */
        count[0] = (char)('1' + starts(run)); count[1] = '\n'; count[2] = 0; /* read before the mark is written again */
        slotPath(path, run, MARK);
        writeFile(path, "");                                               /* removed by the real plugin after 2 min */
        slotPath(path, run, COUNT);
        writeFile(path, count);                                            /* after the mark: never older than it */
    }
    slotPath(path, run, MAIN);
    library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!library) return 0;                                                /* the mark stays: the other slot next time */
    g_real = (const struct PluginAppInfo *)dlsym(library, "pluginAppInfo");
    if (!g_real || !g_real->create) { g_real = 0; return 0; }
    return g_real->create(dispatcher, name, parameters, configuration);
}

static void destroy(void *app)
{
    if (g_real && g_real->destroy) g_real->destroy(app);
}

const struct PluginAppInfo pluginAppInfo = { 1, 0, "NbtAndroidAuto", "NBT-Project", create, destroy };

/*
 * plugin_table.c — the one edit point per plugin (extensibility item 5).
 *
 * Statically linked, compile-time, shared by device and simulator: a
 * plugin is one module plus one row here. Feature-gated plugins wrap
 * their row in the same CONFIG_* the module's sources use (the sim
 * mirrors those defines in sim/CMakeLists.txt).
 *
 * A row's module lives wherever it belongs (its own file here, or its
 * own component — added to REQUIRES); its screens and menu pages join
 * the compile-time tables in ptty_app.c / app_menu_defs.c.
 */

#include "ptty_plugin.h"

extern const pt_plugin_t pacman_plugin;   /* app_pacman.c */
extern const pt_plugin_t saver_plugin;    /* app_saver.c  */

const pt_plugin_t *const pt_plugins[] = {
    &pacman_plugin,
    &saver_plugin,
};
const int pt_plugin_count =
    (int)(sizeof(pt_plugins) / sizeof(pt_plugins[0]));

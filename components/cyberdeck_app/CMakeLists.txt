include(${PROJECT_DIR}/cmake/cyberdeck_component.cmake)

# Secure-store perimeter (see components/storage/CMakeLists.txt): the PIN
# pad screen is part of the excludable vault; the stub keeps the screen
# table linking while nothing ever routes to ST_UNLOCK. The gate is
# defined once in cyberdeck_features.cmake.
include(${PROJECT_DIR}/cmake/cyberdeck_features.cmake)
cyberdeck_keystore_gate()
if(KEYSTORE_ENABLED AND EXISTS ${CMAKE_CURRENT_LIST_DIR}/app_unlock.c)
    set(UNLOCK_SRC app_unlock.c)
else()
    set(UNLOCK_SRC app_unlock_stub.c)
endif()

cyberdeck_component_register(
    SRCS         cyberdeck_app.c app_nav.c app_widgets.c
                 app_statusbar.c session_guard.c notif.c app_notify.c app_notes.c
                 pbar.c island.c app_progress.c app_status.c
                 app_menu_defs.c app_settings.c app_shortcut.c plugin_table.c
                 app_boot.c app_home.c app_host.c app_ask.c app_pacman.c app_pairing.c
                 app_saver.c saver_rain.c saver_fire.c saver_life.c saver_sparks.c
                 saver_snow.c
                 app_hostkey.c app_connect.c app_form.c app_profile.c app_menu.c
                 app_wifiprov.c app_wifinet.c app_kbddev.c app_wifiadd.c app_wifi.c app_wifi_list.c
                 app_sshimport.c ${UNLOCK_SRC}
    INCLUDE_DIRS include
    REQUIRES     storage ssh wifi display vterm pstatus font ui keys
)

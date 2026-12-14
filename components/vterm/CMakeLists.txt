include(${PROJECT_DIR}/cmake/ptty_component.cmake)

pt_component_register(
    SRCS         vterm.c vthost.c
    INCLUDE_DIRS include
    REQUIRES     display tsm pstatus font
)

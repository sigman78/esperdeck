include(${PROJECT_DIR}/cmake/ptty_component.cmake)

pt_component_register(
    SRCS         keys.c keys_chord.c keys_proto.c vtkeys.c
    INCLUDE_DIRS include
)

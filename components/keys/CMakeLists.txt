include(${PROJECT_DIR}/cmake/cyberdeck_component.cmake)

cyberdeck_component_register(
    SRCS         keys.c keys_chord.c keys_proto.c vtkeys.c
    INCLUDE_DIRS include
)

include(${PROJECT_DIR}/cmake/cyberdeck_component.cmake)

cyberdeck_component_register(
    SRCS         pstatus.c
    INCLUDE_DIRS include
)

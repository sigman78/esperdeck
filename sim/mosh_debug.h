#pragma once
#include <stdbool.h>
#include "font.h"

/* The sim's --mosh debug path (mosh_debug.c). */
int sim_mosh_main(int argc, char **argv, font_size_t font, bool headless, bool no_fx);

#pragma once
#include "layout.h"

typedef struct DvrDesktopComposite DvrDesktopComposite;

/* The caller owns a dedicated desktop GL 3.3+ context, current on its
 * presentation thread. No window, swap, clock, waiting or native state
 * is owned here. Create and destroy in that same context. */
DvrDesktopComposite *dvr_desktop_composite_create(void *(*get_proc)(const char *));
void dvr_desktop_composite_destroy(DvrDesktopComposite *);

/* Render only LCD layers to fbo (0 for the window). Layout and settings are
 * supplied by value by the window owner; both textures must already be ready
 * and leased for the draw. Never mutates source textures or native GL state.
 * A false result rejects the draw; there is no delayed-output fallback here.
 * Native window overlays are a separate owner integration requirement. */
int dvr_desktop_composite_draw(DvrDesktopComposite *, unsigned fbo,
    const Layout *, const LayoutConfig *, const unsigned texture[2]);

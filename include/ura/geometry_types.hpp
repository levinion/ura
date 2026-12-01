#pragma once

// Geometry and protocol enums that are used by value in public headers. This
// is the only public header allowed to include a wlroots header; keep it
// limited to plain C types with no keyword-renaming macros.

extern "C" {
#include <wayland-server-protocol.h>
#include <wlr/util/box.h>
}

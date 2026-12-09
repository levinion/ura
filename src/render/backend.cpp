#include "render/backend.hpp"

#include "internal/wlr_headers.hpp"

extern "C" struct wlr_renderer*
ura_renderer_create(struct wlr_backend* backend) {
  return ura_hierro_renderer_create(backend);
}

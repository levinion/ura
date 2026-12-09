#include "ura/render/backend.hpp"

#include "src/internal/wlr_headers.hpp"

extern "C" struct wlr_renderer*
ura_renderer_create(struct wlr_backend* backend) {
  return ura_hierro_renderer_create(backend);
}

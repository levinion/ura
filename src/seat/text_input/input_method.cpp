
#include <cmath>
#include "seat/text_input.hpp"
#include "view/client.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"
#include "view/frame_scheduling.hpp"
#include "view/view_queries.hpp"
#include "view/output.hpp"

namespace ura {

void UraInputMethodPopup::constrain(wlr_text_input_v3* text_input) {
  auto client = UraClient::from(text_input->focused_surface);
  if (client.type != UraSurfaceType::Toplevel)
    return;
  auto parent_entity = client.entity;
  auto* parent = world().registry().try_get<Toplevel>(parent_entity);
  if (!parent)
    return;
  auto cursor_rect = text_input->current.cursor_rectangle;

  auto popup_rect = Rect<int>();

  // transform local coordination to global coordination
  popup_rect.x = cursor_rect.x;
  popup_rect.y = cursor_rect.y + cursor_rect.height;
  popup_rect.width = this->popup_surface->surface->current.width;
  popup_rect.height = this->popup_surface->surface->current.height;

  // constrain to current screen
  auto output_entity = parent->output_entity();
  if (output_entity == entt::null)
    return;
  auto geo = output::logical_geometry(world(), output_entity);
  auto parent_bounds = parent->node().bounds;
  auto parent_x = static_cast<int>(std::lround(parent_bounds.x));
  auto parent_y = static_cast<int>(std::lround(parent_bounds.y));
  auto avaliable_right =
    geo.x + geo.width - (parent_x + popup_rect.x + popup_rect.width);
  auto avaliable_bottom =
    geo.y + geo.height - (parent_y + popup_rect.y + popup_rect.height);
  if (avaliable_right < 0)
    popup_rect.x = geo.x + geo.width - popup_rect.width - parent_x;
  if (avaliable_bottom < 0)
    popup_rect.y -= cursor_rect.height + popup_rect.height;

  wlr_input_popup_surface_v2_send_text_input_rectangle(
    this->popup_surface,
    &cursor_rect
  );

  if (this->geometry != popup_rect) {
    this->geometry = popup_rect;
    request_all_output_frames(world(), true);
  }
}
} // namespace ura

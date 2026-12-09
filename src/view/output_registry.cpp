#include "view/output_registry.hpp"

#include "core/wayland_state.hpp"
#include "core/world_context.hpp"
#include "seat/seat_state.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

OutputRegistry::OutputRegistry(hierro::World& world) : world(&world) {}

void OutputRegistry::add(UraOutput* output) {
  if (!output)
    return;
  this->outputs[output->name] = output;
}

void OutputRegistry::remove(UraOutput* output) {
  if (!output)
    return;
  auto it = this->outputs.find(output->name);
  if (it != this->outputs.end() && it->second == output)
    this->outputs.erase(it);
}

UraOutput* OutputRegistry::current_output() {
  auto* seat = this->world->try_resource<SeatState>();
  auto* wayland = this->world->try_resource<WaylandState>();
  if (!seat || !seat->seat || !wayland || !wayland->output_layout)
    return nullptr;

  auto [px, py] = seat->seat->cursor->position();
  auto* output = wlr_output_layout_output_at(wayland->output_layout, px, py);
  if (!output) {
    double x, y;
    wlr_output_layout_closest_point(
      wayland->output_layout,
      nullptr,
      px,
      py,
      &x,
      &y
    );
    output = wlr_output_layout_output_at(wayland->output_layout, x, y);
  }
  return output ? UraOutput::from(output) : nullptr;
}

UraOutput* OutputRegistry::get_output_by_name(std::string_view name) {
  // TODO: use heterogeneous lookup when the map supports string_view keys.
  auto key = std::string(name);
  auto it = this->outputs.find(key);
  return it == this->outputs.end() ? nullptr : it->second;
}

void OutputRegistry::wake_outputs() {
  for (auto& [name, output] : this->outputs) {
    (void)name;
    if (output && output->dpms_off)
      output->set_dpms_mode(true);
  }
}

} // namespace ura

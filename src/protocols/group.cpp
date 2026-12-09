#include "protocols/protocols.hpp"

namespace ura {

std::string_view WaylandProtocolsPluginGroup::name() const {
  return "ura_wayland_protocols";
}

void WaylandProtocolsPluginGroup::append_to(
  hierro::PluginGroupBuilder& builder
) const {
  builder.add<OutputProtocolPlugin>()
    .add<XdgShellPlugin>()
    .add<LayerShellPlugin>()
    .add<SessionLockPlugin>()
    .add<InputProtocolsPlugin>()
    .add<SurfaceExtensionsPlugin>();
}

hierro::PluginGroupBuilder WaylandProtocolsPluginGroup::build() const {
  hierro::PluginGroupBuilder builder;
  this->append_to(builder);
  return builder;
}

} // namespace ura

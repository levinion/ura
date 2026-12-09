#pragma once

#include <optional>

#include <hierro/core/world.hpp>

#include "scene/layer.hpp"
#include <vector>

#include "view/toplevel.hpp"

namespace ura {

class UraClient;

std::vector<Toplevel*> toplevels(hierro::World& world);
std::vector<entt::entity> layer_shells(hierro::World& world);
std::optional<UraClient> foreground_client(hierro::World& world);
std::optional<UraClient> client_at(hierro::World& world, double lx, double ly);
int get_z_index_by_type(UraLayerShellLayer type);

} // namespace ura

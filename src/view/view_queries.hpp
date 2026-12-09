#pragma once

#include <optional>

#include <hierro/core/world.hpp>

#include "scene/layer.hpp"
#include <vector>

#include "view/toplevel.hpp"

namespace ura {

class Client;

std::vector<Toplevel*> toplevels(hierro::World& world);
std::vector<entt::entity> layer_shells(hierro::World& world);
std::optional<Client> foreground_client(hierro::World& world);
std::optional<Client> client_at(hierro::World& world, double lx, double ly);
int get_z_index_by_type(LayerShellLayer type);

} // namespace ura

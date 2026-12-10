#pragma once

#include <memory>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

#include <wayland-server-core.h>

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "core/wlr.hpp"
#include "util/tag.hpp"

struct wl_display;
struct wlr_ext_workspace_manager_v1;
struct wlr_ext_workspace_group_handle_v1;
struct wlr_ext_workspace_handle_v1;
struct wlr_ext_workspace_v1_commit_event;

namespace ura {

// Adapts Ura's tag model to ext-workspace-v1. Tags remain the source of truth
// for window visibility; this class only publishes them as workspaces.
class ExtWorkspace {
public:
  hierro::World* world = nullptr;
  static std::unique_ptr<ExtWorkspace>
  create(hierro::World& world, wl_display* display);
  ~ExtWorkspace();

  void add_output(hierro::World& world, entt::entity output);
  void remove_output(hierro::World& world, entt::entity output);
  // Reconcile the published workspaces with the tags currently present on
  // outputs and windows. Active output tags are part of that set.
  void refresh();
  void sync_output(hierro::World& world, entt::entity output);
  void sync_all();

private:
  struct Group {
    entt::entity output = entt::null;
    wlr_ext_workspace_group_handle_v1* handle = nullptr;
    std::map<Tag, wlr_ext_workspace_handle_v1*, TagLess> workspaces;
    std::unordered_map<wlr_ext_workspace_handle_v1*, Tag> tags;
  };

  explicit ExtWorkspace(wl_display* display);
  Group* find_group(entt::entity output);
  Group* find_group(wlr_ext_workspace_group_handle_v1* handle);
  void create_workspace(Group& group, const Tag& tag);
  void update_coordinates(Group& group);
  void sync_group(hierro::World& world, Group& group);
  void
  handle_commit(hierro::World& world, wlr_ext_workspace_v1_commit_event* event);

  wlr_ext_workspace_manager_v1* manager = nullptr;
  wlr::SignalGroup signals;
  std::vector<std::unique_ptr<Group>> groups;
  std::set<Tag, TagLess> tag_set;
  std::vector<Tag> tags;
};

} // namespace ura

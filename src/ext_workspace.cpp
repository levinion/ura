#include "core/wlr.hpp"
#include "ext_workspace.hpp"

#include <algorithm>
#include <utility>

#include "core/world_context.hpp"
#include "internal/wlr_headers.hpp"
#include "view/output.hpp"
#include "view/view_queries.hpp"
#include "view/toplevel.hpp"

extern "C" {
#include <wlr/types/wlr_ext_workspace_v1.h>
}

namespace ura {

ExtWorkspace::ExtWorkspace(wl_display* display) {
  this->manager = wlr_ext_workspace_manager_v1_create(display, 1);
  if (!this->manager)
    return;

  this->commit_listener.notify = ExtWorkspace::on_commit;
  wl_signal_add(&this->manager->events.commit, &this->commit_listener);
}

std::unique_ptr<ExtWorkspace> ExtWorkspace::create(wl_display* display) {
  auto manager = std::unique_ptr<ExtWorkspace>(new ExtWorkspace(display));
  if (!manager->manager)
    return {};
  return manager;
}

ExtWorkspace::~ExtWorkspace() {
  for (auto& group : this->groups) {
    for (auto& [_, workspace] : group->workspaces)
      wlr_ext_workspace_handle_v1_destroy(workspace);
    if (group->handle)
      wlr_ext_workspace_group_handle_v1_destroy(group->handle);
  }
  this->groups.clear();
  if (this->manager)
    wl_list_remove(&this->commit_listener.link);
}

ExtWorkspace::Group* ExtWorkspace::find_group(entt::entity output) {
  for (auto& group : this->groups) {
    if (group->output == output)
      return group.get();
  }
  return nullptr;
}

ExtWorkspace::Group*
ExtWorkspace::find_group(wlr_ext_workspace_group_handle_v1* handle) {
  for (auto& group : this->groups) {
    if (group->handle == handle)
      return group.get();
  }
  return nullptr;
}

void ExtWorkspace::create_workspace(Group& group, const Tag& tag) {
  auto& registry = world().registry();
  auto* out = registry.try_get<Output>(group.output);
  if (!out)
    return;
  auto id = out->name + ":" + tag.name();
  auto caps = EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE
    | EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_DEACTIVATE;
  auto* workspace =
    wlr_ext_workspace_handle_v1_create(this->manager, id.c_str(), caps);
  if (!workspace)
    return;
  wlr_ext_workspace_handle_v1_set_name(workspace, tag.name().c_str());
  wlr_ext_workspace_handle_v1_set_group(workspace, group.handle);
  group.workspaces[tag] = workspace;
  group.tags[workspace] = tag;
}

void ExtWorkspace::update_coordinates(Group& group) {
  for (std::size_t i = 0; i < this->tags.size(); ++i) {
    auto it = group.workspaces.find(this->tags[i]);
    if (it == group.workspaces.end())
      continue;
    auto coordinate = static_cast<uint32_t>(i);
    wlr_ext_workspace_handle_v1_set_coordinates(it->second, &coordinate, 1);
  }
}

void ExtWorkspace::sync_group(hierro::World& world, Group& group) {
  auto* tags = world.registry().try_get<OutputTags>(group.output);
  if (!tags)
    return;
  for (auto& [tag, workspace] : group.workspaces) {
    auto active = std::ranges::find(tags->values, tag) != tags->values.end();
    wlr_ext_workspace_handle_v1_set_active(workspace, active);
  }
}

void ExtWorkspace::add_output(hierro::World& world, entt::entity output) {
  auto* out = world.registry().try_get<Output>(output);
  if (!this->manager || !out || !out->handle || this->find_group(output))
    return;

  auto group = std::make_unique<Group>();
  group->output = output;
  group->handle = wlr_ext_workspace_group_handle_v1_create(this->manager, 0);
  if (!group->handle)
    return;
  wlr_ext_workspace_group_handle_v1_output_enter(group->handle, out->handle);
  auto* raw = group.get();
  this->groups.push_back(std::move(group));
  for (auto& tag : this->tags) this->create_workspace(*raw, tag);
  this->update_coordinates(*raw);
  this->sync_group(world, *raw);
}

void ExtWorkspace::remove_output(hierro::World& world, entt::entity output) {
  (void)world;
  auto group = this->find_group(output);
  if (!group)
    return;
  for (auto& [_, workspace] : group->workspaces)
    wlr_ext_workspace_handle_v1_destroy(workspace);
  if (group->handle)
    wlr_ext_workspace_group_handle_v1_destroy(group->handle);
  std::erase_if(this->groups, [&](const auto& candidate) {
    return candidate.get() == group;
  });
}

void ExtWorkspace::refresh() {
  std::set<Tag, TagLess> current;
  auto& registry = world().registry();
  auto outputs = registry.view<OutputTags>();
  for (auto entity : outputs) {
    auto& tags = outputs.get<OutputTags>(entity).values;
    current.insert(tags.begin(), tags.end());
  }
  for (auto* toplevel : toplevels(world())) {
    if (!toplevel)
      continue;
    auto& tags = toplevel->tags().values;
    current.insert(tags.begin(), tags.end());
  }

  this->tag_set = current;
  this->tags.assign(current.begin(), current.end());

  for (auto& group : this->groups) {
    for (auto it = group->workspaces.begin(); it != group->workspaces.end();) {
      if (current.contains(it->first)) {
        ++it;
        continue;
      }
      wlr_ext_workspace_handle_v1_destroy(it->second);
      group->tags.erase(it->second);
      it = group->workspaces.erase(it);
    }
    for (auto& tag : this->tags) {
      if (!group->workspaces.contains(tag))
        this->create_workspace(*group, tag);
    }
    this->update_coordinates(*group);
    this->sync_group(world(), *group);
  }
}

void ExtWorkspace::sync_output(hierro::World& world, entt::entity output) {
  auto group = this->find_group(output);
  if (group)
    this->sync_group(world, *group);
}

void ExtWorkspace::sync_all() {
  for (auto& group : this->groups) this->sync_group(world(), *group);
}

void ExtWorkspace::on_commit(wl_listener* listener, void* data) {
  auto* self = URA_WL_CONTAINER_OF(listener, ExtWorkspace, commit_listener);
  self->handle_commit(
    world(),
    static_cast<wlr_ext_workspace_v1_commit_event*>(data)
  );
}

void ExtWorkspace::handle_commit(
  hierro::World& world,
  wlr_ext_workspace_v1_commit_event* event
) {
  if (!event || !event->requests)
    return;

  struct Desired {
    Group* group;
    std::set<Tag, TagLess> tags;
    bool initialized = false;
    bool has_activate = false;
  };

  std::vector<Desired> desired;
  auto find_desired = [&](Group* group) -> Desired& {
    for (auto& candidate : desired) {
      if (candidate.group == group)
        return candidate;
    }
    desired.push_back(Desired { .group = group, .tags = {} });
    return desired.back();
  };

  wlr::for_each<wlr_ext_workspace_v1_request>(
    event->requests,
    &wlr_ext_workspace_v1_request::link,
    [&](wlr_ext_workspace_v1_request& request) {
      if (
        request.type != WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE
        && request.type != WLR_EXT_WORKSPACE_V1_REQUEST_DEACTIVATE
      )
        return;
      auto* workspace = request.type == WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE
        ? request.activate.workspace
        : request.deactivate.workspace;
      if (!workspace || !workspace->group)
        return;
      auto* group = this->find_group(workspace->group);
      if (!group)
        return;
      auto tag_it = group->tags.find(workspace);
      if (tag_it == group->tags.end())
        return;

      auto& next = find_desired(group);
      if (request.type == WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE) {
        if (!next.has_activate) {
          next.tags.clear();
          next.has_activate = true;
        }
        next.tags.insert(tag_it->second);
      } else {
        if (!next.has_activate && !next.initialized) {
          if (auto* tags = world.registry().try_get<OutputTags>(group->output))
            next.tags.insert(tags->values.begin(), tags->values.end());
        }
        next.tags.erase(tag_it->second);
      }
      next.initialized = true;
    }
  );

  for (auto& item : desired) {
    if (!item.group)
      continue;
    std::vector<Tag> tags(item.tags.begin(), item.tags.end());
    output::set_tags(world, item.group->output, std::move(tags));
  }
}

} // namespace ura

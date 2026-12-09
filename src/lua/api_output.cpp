#include "lua/api.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "lua/api_detail.hpp"
#include "core/entity.hpp"
#include "seat/seat.hpp"
#include "seat/seat.hpp"
#include "util/flexible.hpp"
#include "util/tag.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"

namespace ura::api::core {

using namespace detail;

namespace {

  flexible::object tag_descriptor(const Tag& tag) {
    auto table = flexible::create_table();
    table.set("name", tag.name());
    table.set("namespace", tag.name_space);
    table.set("index", tag.index);
    return table;
  }

  std::vector<Tag> all_tags() {
    std::set<Tag, TagLess> values;
    for (auto entity : registry_of(application_world()).view<OutputTags>()) {
      auto& tags =
        registry_of(application_world()).get<OutputTags>(entity).values;
      values.insert(tags.begin(), tags.end());
    }
    for (auto* toplevel : ToplevelView::all(application_world())) {
      if (toplevel)
        values.insert(
          toplevel->tags().values.begin(),
          toplevel->tags().values.end()
        );
    }
    return { values.begin(), values.end() };
  }

  std::vector<std::string> namespace_names() {
    std::set<std::string> names;
    for (auto& tag : all_tags()) names.insert(tag.name_space);
    std::vector<std::string> sorted(names.begin(), names.end());
    std::sort(sorted.begin(), sorted.end(), [](auto& lhs, auto& rhs) {
      return TagLess {}(Tag { .name_space = lhs }, Tag { .name_space = rhs });
    });
    return sorted;
  }

  std::optional<Tag> active_tag_for(std::string_view name_space) {
    std::optional<Tag> best;
    uint64_t best_lru = 0;
    for (auto& tag : all_tags()) {
      if (tag.name_space != name_space)
        continue;
      for (auto* toplevel : ToplevelView::all(application_world())) {
        if (!toplevel || !toplevel->tags().contains(tag))
          continue;
        auto lru = toplevel->lru;
        if (!best || lru > best_lru) {
          best = tag;
          best_lru = lru;
        }
      }
    }
    return best;
  }

  std::pair<entt::entity, std::optional<Tag>> current_output_tag() {
    auto output = output::current(application_world());
    if (output == entt::null)
      return { entt::null, {} };
    auto* tags = registry_of(application_world()).try_get<OutputTags>(output);
    if (!tags || tags->values.empty())
      return { output, {} };
    return { output, tags->values.front() };
  }

  bool set_output_tag(entt::entity output, const Tag& tag) {
    if (output == entt::null)
      return false;
    output::set_tags(application_world(), output, { tag });
    return true;
  }

} // namespace

sol::optional<uint64_t> get_output(std::string name) {
  auto output = output::find_by_name(application_world(), name);
  if (output == entt::null)
    return {};
  return output::id(application_world(), output);
}

bool set_current_tag(std::string name) {
  auto tag = Tag::parse_or_default(name);
  if (!tag)
    return false;
  auto [output, current] = current_output_tag();
  (void)current;
  return set_output_tag(output, *tag);
}

flexible::object get_output_logical_geometry(uint64_t id) {
  auto output = output::find_by_id(application_world(), id);
  if (output == entt::null)
    return {};
  return rect_table(output::logical_geometry(application_world(), output));
}

flexible::object get_all_outputs() {
  auto table = flexible::create_table();
  for (auto output : registry_of(application_world()).view<Output>())
    table.add(output::id(application_world(), output));
  return table;
}

void set_output_dpms(uint64_t id, bool flag) {
  auto output = output::find_by_id(application_world(), id);
  if (output != entt::null)
    output::set_dpms_mode(application_world(), output, flag);
}

sol::optional<std::string> get_output_name(uint64_t id) {
  auto output = output::find_by_id(application_world(), id);
  if (output == entt::null)
    return {};
  return registry_of(application_world()).get<Output>(output).name;
}

bool shift_window_tag_index(int delta, bool update_output) {
  auto* window = seat_state().seat ? seat_state().focused_toplevel() : nullptr;
  auto [output, tag] = current_output_tag();
  if (!window || output == entt::null || !tag)
    return false;

  auto index = tag->index + delta;
  if (index < 1)
    return false;
  Tag next { .name_space = tag->name_space, .index = index };
  window->set_tags({ next });
  if (update_output)
    set_output_tag(output, next);
  return true;
}

flexible::object get_active_tag(std::string name_space) {
  auto tag = active_tag_for(name_space);
  if (!tag)
    return {};
  return tag_descriptor(*tag);
}

flexible::object get_output_tags(uint64_t id) {
  auto output = output::find_by_id(application_world(), id);
  if (output == entt::null)
    return {};
  return tag_table(
    registry_of(application_world()).get<OutputTags>(output).values
  );
}

flexible::object get_current_tag() {
  auto [output, tag] = current_output_tag();
  (void)output;
  if (!tag)
    return {};
  return tag_descriptor(*tag);
}

bool shift_tag_index(int delta) {
  auto [output, tag] = current_output_tag();
  if (output == entt::null || !tag)
    return false;
  auto index = tag->index + delta;
  if (index < 1)
    return false;
  return set_output_tag(
    output,
    Tag { .name_space = tag->name_space, .index = index }
  );
}

void set_output_tags(uint64_t id, std::vector<std::string> tags) {
  auto output = output::find_by_id(application_world(), id);
  if (output == entt::null)
    return;
  output::set_tags(application_world(), output, parse_tags(tags));
}

flexible::object get_namespaces() {
  auto table = flexible::create_table();
  for (auto& name : namespace_names()) table.add(name);
  return table;
}

bool switch_tag_namespace(int delta) {
  auto [output, tag] = current_output_tag();
  if (output == entt::null || !tag)
    return false;
  auto namespaces = namespace_names();
  auto it = std::ranges::find(namespaces, tag->name_space);
  if (it == namespaces.end())
    return false;
  auto position = std::distance(namespaces.begin(), it);
  auto target = position + delta;
  if (target < 0 || target >= static_cast<std::ptrdiff_t>(namespaces.size()))
    return false;
  auto active = active_tag_for(namespaces[target]);
  if (!active)
    return false;
  return set_output_tag(output, *active);
}

sol::optional<uint64_t> get_current_output() {
  auto output = output::current(application_world());
  if (output == entt::null)
    return {};
  return output::id(application_world(), output);
}

sol::optional<float> get_output_scale(uint64_t id) {
  auto output = output::find_by_id(application_world(), id);
  if (output == entt::null)
    return {};
  return output::scale(application_world(), output);
}

flexible::object get_output_usable_geometry(uint64_t id) {
  auto output = output::find_by_id(application_world(), id);
  if (output == entt::null)
    return {};
  return rect_table(
    registry_of(application_world()).get<Output>(output).usable_area
  );
}

flexible::object get_tags() {
  auto table = flexible::create_table();
  for (auto& tag : all_tags()) table.add(tag_descriptor(tag));
  return table;
}

flexible::object get_tag(std::string name) {
  auto tag = Tag::parse_or_default(name);
  if (!tag)
    return {};
  return tag_descriptor(*tag);
}

bool set_tag_index(int index) {
  if (index < 1)
    return false;
  auto [output, tag] = current_output_tag();
  if (output == entt::null || !tag)
    return false;
  return set_output_tag(
    output,
    Tag { .name_space = tag->name_space, .index = index }
  );
}

} // namespace ura::api::core

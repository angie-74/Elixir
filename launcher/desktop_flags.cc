#include "ui/app.h"

#include <algorithm>
#include <filesystem>

#include "core/sha256.h"

namespace elixir::launcher::ui {
namespace {

std::string FlagError(std::string_view reason) {
  Json result = Json::MakeObject();
  result.Set("error", reason);
  return result.Dump(-1);
}

const char* ControlName(fflags::PresetControl control) {
  switch (control) {
    case fflags::PresetControl::kToggle: return "toggle";
    case fflags::PresetControl::kChoice: return "choice";
    case fflags::PresetControl::kSlider: return "slider";
    case fflags::PresetControl::kToggleSlider: return "toggleSlider";
  }
  return "choice";
}

Json DescribePreset(const fflags::Preset& preset, const fflags::FlagSet& flags) {
  Json row = Json::MakeObject();
  row.Set("id", preset.id);
  row.Set("group", preset.group);
  row.Set("title", preset.title);
  row.Set("description", preset.description);
  row.Set("note", preset.note);
  row.Set("control", ControlName(preset.control));
  row.Set("lowLabel", preset.low_label);
  row.Set("highLabel", preset.high_label);
  row.Set("showValue", preset.show_value);
  row.Set("selected", fflags::ActivePresetOption(preset, flags));
  Json keys = Json::MakeArray();
  for (const auto& name : preset.options.front().remove) keys.Push(name);
  row.Set("keys", std::move(keys));
  Json labels = Json::MakeArray();
  Json values = Json::MakeArray();
  for (const auto& option : preset.options) {
    labels.Push(option.label);
    Json mapping = Json::MakeObject();
    for (const auto& flag : option.set) mapping.Set(flag.name, flag.value);
    values.Push(std::move(mapping));
  }
  row.Set("options", std::move(labels));
  row.Set("values", std::move(values));
  return row;
}

}

std::string App::DesktopFlags(const Json& request) {
  const auto action = request.GetString("action");
  if (action != "flags-read" && action != "flags-save") return FlagError("Unknown Fast Flags action.");
  if (fast_flags_dirty()) return FlagError("Finish saving your Fast Flags in settings, then reload.");
  const std::filesystem::path path(FflagsPath());
  fflags::FlagEditor editor;
  std::string load_error;
  if (!editor.Load(path, &load_error)) return FlagError(load_error);
  auto flags = editor.flags();
  const auto& allowlist = editor.allowlist();
  const auto editable = [&](const std::string& name) {
    return allowlist.Contains(name) &&
           (!fast_flags_.editor || !fast_flags_.editor->runtime_mandatory().Contains(name));
  };
  std::vector<const fflags::Preset*> presets;
  for (const auto& preset : fflags::BuiltinPresets()) {
    if (preset.options.empty()) continue;
    const auto& names = preset.options.front().remove;
    if (std::all_of(names.begin(), names.end(), editable)) presets.push_back(&preset);
  }
  bool enabled = config_.advanced.manage_fast_flags;
  const auto revision = [&](const std::string& document) {
    return Sha256Hex(path.u8string() + (enabled ? "\non\n" : "\noff\n") + document);
  };
  const std::string original = fflags::SerializeFlagsJson(flags);
  if (action == "flags-save") {
    const auto version = revision(original);
    if (version.empty() || request.GetString("revision") != version)
      return FlagError("Fast Flags changed since you loaded them. Reload before saving.");
    if (const Json* manage = request.Find("enabled")) {
      if (!manage->is_bool()) return FlagError("Choose whether Elixir should manage Fast Flags.");
      enabled = manage->AsBool(enabled);
    }
    if (const Json* changes = request.Find("presets")) {
      if (!changes->is_object()) return FlagError("Expected a set of Fast Flag presets.");
      for (const auto& [id, choice] : changes->members()) {
        const auto it = std::find_if(presets.begin(), presets.end(), [&name = id](const auto* preset) {
          return preset->id == name;
        });
        const auto index = choice.AsInt(-1);
        if (it == presets.end() || !choice.is_integer() || index < 0 ||
            static_cast<std::size_t>(index) >= (*it)->options.size())
          return FlagError("Choose a valid Fast Flag preset and option.");
        fflags::ApplyPresetOption((*it)->options[static_cast<std::size_t>(index)], &flags);
      }
    }
    if (const Json* changes = request.Find("flags")) {
      if (!changes->is_object()) return FlagError("Expected a set of Fast Flags.");
      for (const auto& [name, value] : changes->members()) {
        if (!editable(name)) return FlagError("That Fast Flag is unavailable for local changes.");
        if (value.is_null()) {
          flags.Remove(name);
          continue;
        }
        if (!value.is_string()) return FlagError("Enter a text value for " + name + ".");
        auto checked = fflags::NormalizeValue(fflags::ClassifyFlagName(name), value.string_ref());
        if (!checked.valid) return FlagError(name + " " + checked.message + ".");
        flags.Set(name, std::move(checked.normalized));
      }
    }
  }

  const auto document = action == "flags-save" ? fflags::SerializeFlagsJson(flags) : original;
  const auto version = revision(document);
  if (version.empty()) return FlagError("Could not check the Fast Flags version.");
  Json result = Json::MakeObject();
  result.Set("revision", version);
  result.Set("enabled", enabled);
  Json available = Json::MakeArray();
  Json values = Json::MakeObject();
  for (const auto& entry : allowlist.entries()) {
    if (!editable(entry.name)) continue;
    Json item = Json::MakeObject();
    item.Set("name", entry.name);
    const auto type = fflags::ClassifyFlagName(entry.name);
    item.Set("type", type == fflags::FlagType::kBool ? "bool" : type == fflags::FlagType::kInt ? "int" : "string");
    item.Set("group", entry.group);
    available.Push(std::move(item));
    if (const auto* value = flags.Find(entry.name)) values.Set(entry.name, *value);
  }
  result.Set("available", std::move(available));
  result.Set("flags", std::move(values));
  Json options = Json::MakeArray();
  for (const auto* preset : presets) options.Push(DescribePreset(*preset, flags));
  result.Set("presets", std::move(options));
  const auto response = result.Dump(-1);
  if (response.size() > (1u << 20)) return FlagError("Fast Flag values are too large for the editor.");
  if (action == "flags-read") return response;

  const bool toggle_changed = enabled != config_.advanced.manage_fast_flags;
  if (toggle_changed) {
    auto next = config_;
    next.advanced.manage_fast_flags = enabled;
    std::wstring reason;
    if (!store_.Save(next, &reason)) return FlagError(WideToUtf8(reason));
  }
  if (document != original) {
    std::string reason;
    if (!fflags::SaveFlagsFile(path, flags, &reason)) {
      std::wstring restore_error;
      if (toggle_changed && !store_.Save(config_, &restore_error)) {
        config_.advanced.manage_fast_flags = enabled;
        reason += ". Could not restore the management setting. " + WideToUtf8(restore_error);
      }
      return FlagError(reason);
    }
    if (fast_flags_.editor) LoadFastFlags(true);
  }
  config_.advanced.manage_fast_flags = enabled;
  Invalidate();
  return response;
}

}

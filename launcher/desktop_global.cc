#include "ui/app.h"

#include <charconv>

#include "core/util.h"

namespace elixir::launcher::ui {
namespace {

std::string GlobalError(std::string message) {
  Json reply = Json::MakeObject();
  reply.Set("error", std::move(message));
  return reply.Dump(-1);
}

Json Decimal(const std::optional<float>& value) {
  if (!value) return {};
  char text[32];
  const auto end = std::to_chars(text, text + sizeof(text), *value);
  return Json::Parse(std::string_view(text, end.ptr - text), nullptr).value_or(Json());
}

}

std::string App::DesktopGlobal(const Json& request) {
  const std::string action = request.GetString("action");
  if (action != "global-read" && action != "global-save") return GlobalError("Unknown game settings request.");
  const auto in_use = [this] { return runtime_.running || global_data_in_use_ || switching_ || preparing_assets_; };
  RefreshGlobalSettings();
  if (action == "global-save") {
    if (in_use()) return GlobalError("Close Roblox in this profile before changing its settings.");
    if (!global_settings_) return GlobalError(WideToUtf8(global_settings_error_));
    const auto key = request.GetString("field");
    const auto* input = request.Find("value");
    if (!input || !(input->is_number() || input->is_string() || input->is_bool()))
      return GlobalError("Enter a value for this setting.");
    std::string value = input->is_string() ? TrimAscii(input->string_ref()) : input->Dump(-1);
    std::wstring error;
    if (key == "readOnly") {
      value = ToLowerAscii(value);
      if (value != "true" && value != "false") return GlobalError("Choose whether to lock the settings file.");
      if (!SetGlobalSettingsReadOnly(paths_, value == "true", &error)) return GlobalError(WideToUtf8(error));
    } else {
      GlobalSetting field;
      if (key == "quality") field = GlobalSetting::kQualityLevel;
      else if (key == "sensitivity") field = GlobalSetting::kMouseSensitivity;
      else if (key == "transparency") field = GlobalSetting::kTransparency;
      else if (key == "textSize") field = GlobalSetting::kTextSize;
      else if (key == "reducedMotion") field = GlobalSetting::kReducedMotion;
      else if (key == "fps") {
        field = GlobalSetting::kFramerateCap;
        if (value.empty() || ToLowerAscii(value) == "default") value = "-1";
      } else {
        return GlobalError("Unknown Roblox setting.");
      }
      if (!SaveGlobalSetting(paths_, field, value, &error)) return GlobalError(WideToUtf8(error));
    }
    RefreshGlobalSettings();
    if (!global_settings_) return GlobalError(WideToUtf8(global_settings_error_));
  }

  const auto settings = global_settings_.value_or(GlobalSettings{});
  Json reply = Json::MakeObject();
  reply.Set("quality", settings.quality_level ? Json(*settings.quality_level) : Json());
  reply.Set("fps", settings.framerate_cap ? Json(*settings.framerate_cap) : Json());
  reply.Set("textSize", settings.text_size ? Json(*settings.text_size) : Json());
  reply.Set("sensitivity", Decimal(settings.mouse_sensitivity));
  reply.Set("transparency", Decimal(settings.transparency));
  reply.Set("reducedMotion", settings.reduced_motion ? Json(*settings.reduced_motion) : Json());
  reply.Set("readOnly", settings.read_only);
  reply.Set("inUse", in_use());
  reply.Set("qualityOverride", WideToUtf8(global_quality_override_));
  reply.Set("unavailable", WideToUtf8(global_settings_error_));
  return reply.Dump(-1);
}

}

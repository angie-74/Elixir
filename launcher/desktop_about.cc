#include "ui/app.h"

#include <charconv>
#include <regex>
#include <sstream>

#include "resource.h"

namespace elixir::launcher::ui {
namespace {

constexpr char kCredits[] =
    "Elixir Project Authors\n\n"
    "Mocktail contributors\n"
    "komaruworld, 珍惜, Savva, farwhile, glook9001, LightZirconite, Obsidian, techs-sus, vii, "
    "Gurov, Haumea, Lupey, Mia, Mohamed Maatallah, Twig6943, caly, exefer, hxehex.real, native, reqhald\n\n"
    "Design and features\n"
    "Bloxstrap and Fishstrap provided the model for the launcher, Fast Flags and mods. "
    "Kuro Launcher inspired the home screen. Phosphor supplied the icons. "
    "The Discord integration draws on discord-rpc-csharp.\n\n"
    "Runtime and tools\n"
    "Elixir builds on Mocktail and uses mcpelauncher-linker by ChristopherHX and MCMrARM, "
    "bionic from the Android Open Source Project and utf8proc. The desktop uses Tauri, React and Inter. "
    "The project also draws on published work from Android Compatibility Layer, libhybris and Cordial.";

std::string ReportHeader(const CrashLogEntry& entry) {
  HANDLE file = CreateFileW(entry.path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (file == INVALID_HANDLE_VALUE) return {};
  BY_HANDLE_FILE_INFORMATION info{};
  char bytes[8192];
  DWORD read = 0;
  const bool ok = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
                  !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
                  info.nNumberOfLinks == 1 && ReadFile(file, bytes, sizeof(bytes), &read, nullptr);
  CloseHandle(file);
  if (!ok || !read) return {};
  std::string text(bytes, read);
  for (unsigned char c : text) {
    if (c < 32 && c != '\r' && c != '\n' && c != '\t') return {};
  }
  text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
  const auto split = text.find("\n\n");
  if (split != std::string::npos) text.resize(split);
  if (text.rfind("Elixir crash report\n", 0) != 0 && text.rfind("Elixir session report\n", 0) != 0) return {};
  return text;
}

std::string ReportSummary(const std::string& header) {
  static const std::regex version(R"(^version: (?:elixir-runtime )?([0-9]{1,4}(?:\.[0-9]{1,5}){2,3})$)");
  static const std::regex exception(R"(^exception: 0x([0-9a-fA-F]{8})(?: |$))");
  static const std::regex ended(R"(^what happened: Roblox's process ended ([0-9]{1,6}) s after Play with exit code 0x([0-9a-fA-F]{8})(?: |$))");
  std::istringstream input(header);
  std::string line, result, code;
  std::getline(input, result);
  while (std::getline(input, line)) {
    std::smatch match;
    if (std::regex_match(line, match, version)) {
      result += "\nElixir " + match[1].str();
    } else if (std::regex_search(line, match, exception)) {
      code = match[1].str();
    } else if (std::regex_search(line, match, ended)) {
      result += "\nRoblox exited " + match[1].str() + " s after launch.";
      code = match[2].str();
    } else if (line.rfind("what happened: Roblox was stopped from Elixir ", 0) == 0) {
      result += "\nRoblox was stopped before its window appeared.";
    } else if (line.rfind("what happened: Roblox has not shown its window ", 0) == 0) {
      result += "\nRoblox was still starting when Elixir wrote this report.";
    } else if (line.rfind("fault: read of address ", 0) == 0) {
      result += "\nThe process could not read memory.";
    } else if (line.rfind("fault: write of address ", 0) == 0) {
      result += "\nThe process could not write to memory.";
    } else if (line.rfind("fault: execute of address ", 0) == 0) {
      result += "\nThe process could not execute an instruction.";
    }
  }
  if (!code.empty()) {
    DWORD value = 0;
    std::from_chars(code.data(), code.data() + code.size(), value, 16);
    const auto description = RuntimeExitCodeName(value);
    result += "\nWindows code 0x" + code;
    if (!description.empty()) result += " (" + description + ")";
  }
  return result;
}

}

std::string App::DesktopAbout(const Json& request) {
  const bool detail = request.GetString("action") == "about-report";
  const auto id = request.GetString("id");
  Json result = Json::MakeObject();
  Json reports = Json::MakeArray();
  if (IsRealDirectoryBelow(paths_.data_root, paths_.crashes_dir)) {
    static const std::wregex name_pattern(LR"((?:crash|ended)-[0-9]{8}-[0-9]{6}(?:-[0-9]{3})?\.txt)");
    for (const auto& entry : ListCrashLogs(paths_.crashes_dir)) {
      if (entry.is_dump || !std::regex_match(entry.name, name_pattern)) continue;
      const auto name = WideToUtf8(entry.name);
      if (detail && id != name) continue;
      const auto header = ReportHeader(entry);
      if (header.empty()) continue;
      if (detail) {
        result.Set("text", ReportSummary(header));
        return result.Dump(-1);
      }
      Json row = Json::MakeObject();
      row.Set("id", name);
      row.Set("name", name);
      row.Set("date", WideToUtf8(FormatFileTimeLocal(entry.modified)));
      reports.Push(std::move(row));
      if (reports.items().size() == 100) break;
    }
  }
  if (detail) return R"({"error":"This report is no longer available."})";
  std::string license, notices;
  if (!LoadResourceText(IDR_LICENSE, &license) || !LoadResourceText(IDR_THIRD_PARTY_NOTICES, &notices))
    return R"({"error":"The bundled license text is missing."})";
  result.Set("credits", kCredits);
  result.Set("licenses", license + "\n\n" + notices);
  result.Set("reports", std::move(reports));
  const auto output = result.Dump(-1);
  if (output.size() > (1u << 20)) return R"({"error":"The bundled notices are too large to display."})";
  return output;
}

}

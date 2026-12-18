#ifndef ELIXIR_LAUNCHER_UI_DESKTOP_PROFILE_H_
#define ELIXIR_LAUNCHER_UI_DESKTOP_PROFILE_H_

#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

#include "ui/account_list.h"

namespace elixir::launcher::ui {

inline constexpr wchar_t kDesktopProfileFile[] = L"selected-profile.txt";

inline bool DesktopProfileId(const std::string& text) {
  return !text.empty() && text.size() <= 18 && text.front() != '0' &&
         text.find_first_not_of("0123456789") == std::string::npos;
}

struct DesktopWindow {
  int number;
  DWORD pid;
  std::wstring account;
};

struct DesktopRoute {
  enum class Kind { kPrimary, kWindow, kSaved, kUnavailable };
  Kind kind;
  std::size_t index = 0;
};

inline std::wstring InitialDesktopProfile(const std::vector<AccountRow>& accounts, const std::wstring& primary) {
  const AccountRow* active = nullptr;
  int count = 0;
  for (const auto& row : accounts) {
    if (!primary.empty() && row.account.id == primary) return primary;
    if (row.use != AccountUse::kNotOpen) {
      ++count;
      active = &row;
    }
  }
  return count == 1 ? active->account.id : std::wstring{};
}

inline DesktopRoute ResolveDesktopPlay(const std::wstring& profile, const std::wstring& primary,
                                       bool primary_busy, const std::vector<AccountRow>& accounts,
                                       const std::vector<DesktopWindow>& windows) {
  using Kind = DesktopRoute::Kind;
  if (profile.empty()) {
    for (std::size_t i = 0; i < windows.size(); ++i) {
      if (windows[i].number == 1) return {Kind::kWindow, i};
    }
    if (primary_busy || (!accounts.empty() && primary.empty())) return {Kind::kUnavailable};
    return {Kind::kPrimary};
  }
  for (std::size_t i = 0; i < accounts.size(); ++i) {
    if (accounts[i].account.id != profile) continue;
    std::size_t match = windows.size();
    for (std::size_t j = 0; j < windows.size(); ++j) {
      if (windows[j].account != profile) continue;
      if (match != windows.size()) return {Kind::kUnavailable};
      match = j;
    }
    if (match != windows.size()) return {Kind::kWindow, match};
    if (accounts[i].use != AccountUse::kNotOpen) return {Kind::kUnavailable};
    if (profile == primary) return {primary_busy ? Kind::kUnavailable : Kind::kPrimary};
    return {Kind::kSaved, i};
  }
  return {Kind::kUnavailable};
}

}

#endif

#include <windows.h>

#include "ui/desktop_profile.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace elixir::launcher::ui {
namespace {

using Route = DesktopRoute::Kind;

AccountRow ProfileRow(const wchar_t* id, AccountUse use = AccountUse::kNotOpen) {
  AccountRow row;
  row.account.id = id;
  row.account.display_name = L"Player";
  row.use = use;
  return row;
}

TEST(InitialDesktopProfile, PrefersRecognizedPrimaryOverOtherActiveAccounts) {
  const std::vector<AccountRow> rows = {
      ProfileRow(L"11", AccountUse::kInGame), ProfileRow(L"22"), ProfileRow(L"33", AccountUse::kOpen)};
  EXPECT_EQ(InitialDesktopProfile(rows, L"22"), L"22");
}

TEST(InitialDesktopProfile, FollowsOneActiveAccountWhenPrimaryIsUnknown) {
  for (const auto use : {AccountUse::kOpen, AccountUse::kInGame}) {
    const std::vector<AccountRow> rows = {ProfileRow(L"11"), ProfileRow(L"22", use)};
    EXPECT_EQ(InitialDesktopProfile(rows, L""), L"22");
    EXPECT_EQ(InitialDesktopProfile(rows, L"99"), L"22");
  }
}

TEST(InitialDesktopProfile, NeverChoosesAnUnrequestedSavedLogin) {
  EXPECT_TRUE(InitialDesktopProfile({}, L"").empty());
  EXPECT_TRUE(InitialDesktopProfile({ProfileRow(L"11")}, L"").empty());
  EXPECT_TRUE(InitialDesktopProfile({ProfileRow(L"11"), ProfileRow(L"22")}, L"99").empty());
}

TEST(InitialDesktopProfile, LeavesAmbiguousActiveAccountsUnselected) {
  const std::vector<AccountRow> rows = {
      ProfileRow(L"11", AccountUse::kOpen), ProfileRow(L"22", AccountUse::kInGame)};
  EXPECT_TRUE(InitialDesktopProfile(rows, L"").empty());
  EXPECT_TRUE(InitialDesktopProfile(rows, L"99").empty());
}

TEST(DesktopPlay, StartsPrimaryWithoutAnAccountWhenNoProfilesAreSaved) {
  EXPECT_EQ(ResolveDesktopPlay(L"", L"", false, {}, {}).kind, Route::kPrimary);
  EXPECT_EQ(ResolveDesktopPlay(L"local", L"", false, {}, {}).kind, Route::kPrimary);
}

TEST(DesktopPlay, RequiresSelectionInsteadOfPickingTheFirstSavedAccount) {
  EXPECT_EQ(ResolveDesktopPlay(L"", L"", false, {ProfileRow(L"11")}, {}).kind, Route::kUnavailable);
  EXPECT_EQ(ResolveDesktopPlay(L"", L"", false, {ProfileRow(L"11"), ProfileRow(L"22")}, {}).kind,
            Route::kUnavailable);
}

TEST(DesktopPlay, LocalKeepsTheCurrentPrimaryLogin) {
  const std::vector<AccountRow> rows = {ProfileRow(L"11"), ProfileRow(L"22")};
  EXPECT_EQ(ResolveDesktopPlay(L"local", L"22", false, rows, {}).kind, Route::kPrimary);
  EXPECT_EQ(ResolveDesktopPlay(L"local", L"", false, rows, {}).kind, Route::kPrimary);
}

TEST(DesktopPlay, LocalAndUnselectedReuseOnlyThePrimaryWindow) {
  const std::vector<AccountRow> rows = {
      ProfileRow(L"11", AccountUse::kOpen), ProfileRow(L"22", AccountUse::kInGame)};
  const std::vector<DesktopWindow> windows = {{5, 202, L"22"}, {1, 102, L"11"}};
  for (const auto choice : {L"local", L""}) {
    const auto result = ResolveDesktopPlay(choice, L"11", true, rows, windows);
    ASSERT_EQ(result.kind, Route::kWindow);
    EXPECT_EQ(result.index, 1u);
    EXPECT_EQ(ResolveDesktopPlay(choice, L"11", true, rows, {windows.front()}).kind, Route::kUnavailable);
  }
}

TEST(DesktopPlay, SeparatelyBusyPrimaryCannotBeReplacedBySavedLogin) {
  const std::vector<AccountRow> rows = {ProfileRow(L"11"), ProfileRow(L"22")};
  EXPECT_EQ(ResolveDesktopPlay(L"11", L"11", true, rows, {}).kind, Route::kUnavailable);
  EXPECT_EQ(ResolveDesktopPlay(L"", L"11", false, rows, {}).kind, Route::kPrimary);
}

TEST(DesktopPlay, SelectedSignedInPrimaryNeedsNoAccountSwitch) {
  const std::vector<AccountRow> rows = {ProfileRow(L"11"), ProfileRow(L"22")};
  EXPECT_EQ(ResolveDesktopPlay(L"22", L"22", false, rows, {}).kind, Route::kPrimary);
}

TEST(DesktopPlay, MatchesClosedAccountByIdDespiteIdenticalDisplayNamesAndReordering) {
  const std::vector<AccountRow> rows = {ProfileRow(L"11"), ProfileRow(L"9007199254740993")};
  const auto first = ResolveDesktopPlay(L"9007199254740993", L"11", false, rows, {});
  ASSERT_EQ(first.kind, Route::kSaved);
  EXPECT_EQ(first.index, 1u);
  const auto moved = ResolveDesktopPlay(L"9007199254740993", L"11", false, {rows[1], rows[0]}, {});
  ASSERT_EQ(moved.kind, Route::kSaved);
  EXPECT_EQ(moved.index, 0u);
}

TEST(DesktopPlay, RejectsRemovedExplicitProfileEvenWhenPrimaryStillHasItsId) {
  const std::vector<AccountRow> rows = {ProfileRow(L"11")};
  EXPECT_EQ(ResolveDesktopPlay(L"22", L"22", false, rows, {}).kind, Route::kUnavailable);
  EXPECT_EQ(ResolveDesktopPlay(L"22", L"11", false, rows, {}).kind, Route::kUnavailable);
}

TEST(DesktopPlay, ReturnsTheWindowIndexForTheSelectedAccount) {
  const std::vector<AccountRow> rows = {
      ProfileRow(L"11", AccountUse::kOpen), ProfileRow(L"22", AccountUse::kInGame)};
  const std::vector<DesktopWindow> windows = {{4, 231, L"22"}, {1, 102, L"11"}};
  const auto extra = ResolveDesktopPlay(L"22", L"11", true, rows, windows);
  ASSERT_EQ(extra.kind, Route::kWindow);
  EXPECT_EQ(extra.index, 0u);
  const auto primary = ResolveDesktopPlay(L"11", L"11", true, rows, windows);
  ASSERT_EQ(primary.kind, Route::kWindow);
  EXPECT_EQ(primary.index, 1u);
}

TEST(DesktopPlay, ClosedProfileCanLaunchAlongsideAnotherOpenAccount) {
  const std::vector<AccountRow> rows = {ProfileRow(L"11", AccountUse::kOpen), ProfileRow(L"22")};
  const auto route = ResolveDesktopPlay(L"22", L"11", true, rows, {{1, 102, L"11"}});
  ASSERT_EQ(route.kind, Route::kSaved);
  EXPECT_EQ(route.index, 1u);
}

TEST(DesktopPlay, NeverRedirectsAnInUseProfileToADifferentWindow) {
  for (const auto use : {AccountUse::kOpen, AccountUse::kInGame}) {
    const std::vector<AccountRow> rows = {ProfileRow(L"11", AccountUse::kOpen), ProfileRow(L"22", use)};
    EXPECT_EQ(ResolveDesktopPlay(L"22", L"11", true, rows, {{1, 102, L"11"}}).kind, Route::kUnavailable);
    EXPECT_EQ(ResolveDesktopPlay(L"22", L"22", true, rows, {}).kind, Route::kUnavailable);
  }
}

TEST(DesktopPlay, RejectsDuplicateMatchingWindows) {
  const std::vector<AccountRow> rows = {ProfileRow(L"11"), ProfileRow(L"22", AccountUse::kInGame)};
  const std::vector<DesktopWindow> windows = {{3, 201, L"22"}, {5, 202, L"22"}};
  EXPECT_EQ(ResolveDesktopPlay(L"22", L"11", false, rows, windows).kind, Route::kUnavailable);
}

}
}
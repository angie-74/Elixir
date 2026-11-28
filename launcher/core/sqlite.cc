// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/sqlite.h"

#include <windows.h>

#include <utility>

#include "core/i18n.h"
#include "core/util.h"

namespace elixir::launcher {

namespace {

constexpr int kOk = 0;
constexpr int kRow = 100;
constexpr int kDone = 101;
constexpr int kNull = 5;
constexpr int kOpenReadOnly = 0x1;
constexpr int kOpenReadWrite = 0x2;
constexpr int kOpenCreate = 0x4;
constexpr int kBusyTimeoutMs = 2000;

using Destructor = void (*)(void*);

struct Api {
  int (*open_v2)(const char*, void**, int, const char*) = nullptr;
  int (*close)(void*) = nullptr;
  int (*busy_timeout)(void*, int) = nullptr;
  int (*exec)(void*, const char*, int (*)(void*, int, char**, char**), void*, char**) = nullptr;
  void (*free)(void*) = nullptr;
  int (*prepare_v2)(void*, const char*, int, void**, const char**) = nullptr;
  int (*step)(void*) = nullptr;
  int (*reset)(void*) = nullptr;
  int (*finalize)(void*) = nullptr;
  int (*bind_blob)(void*, int, const void*, int, Destructor) = nullptr;
  int (*bind_int64)(void*, int, std::int64_t) = nullptr;
  int (*bind_null)(void*, int) = nullptr;
  int (*column_type)(void*, int) = nullptr;
  std::int64_t (*column_int64)(void*, int) = nullptr;
  const void* (*column_blob)(void*, int) = nullptr;
  int (*column_bytes)(void*, int) = nullptr;
  const char* (*errmsg)(void*) = nullptr;
  bool loaded = false;
};

template <typename Function>
bool Resolve(HMODULE module, const char* name, Function* target) {
  *target = reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(module, name)));
  return *target != nullptr;
}

const Api& Sqlite() {
  static const Api api = [] {
    Api loaded;
    const HMODULE module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module == nullptr) return loaded;
    loaded.loaded = Resolve(module, "sqlite3_open_v2", &loaded.open_v2) && Resolve(module, "sqlite3_close", &loaded.close) &&
                    Resolve(module, "sqlite3_busy_timeout", &loaded.busy_timeout) &&
                    Resolve(module, "sqlite3_exec", &loaded.exec) && Resolve(module, "sqlite3_free", &loaded.free) &&
                    Resolve(module, "sqlite3_prepare_v2", &loaded.prepare_v2) &&
                    Resolve(module, "sqlite3_step", &loaded.step) && Resolve(module, "sqlite3_reset", &loaded.reset) &&
                    Resolve(module, "sqlite3_finalize", &loaded.finalize) &&
                    Resolve(module, "sqlite3_bind_blob", &loaded.bind_blob) &&
                    Resolve(module, "sqlite3_bind_int64", &loaded.bind_int64) &&
                    Resolve(module, "sqlite3_bind_null", &loaded.bind_null) &&
                    Resolve(module, "sqlite3_column_type", &loaded.column_type) &&
                    Resolve(module, "sqlite3_column_int64", &loaded.column_int64) &&
                    Resolve(module, "sqlite3_column_blob", &loaded.column_blob) &&
                    Resolve(module, "sqlite3_column_bytes", &loaded.column_bytes) &&
                    Resolve(module, "sqlite3_errmsg", &loaded.errmsg);
    return loaded;
  }();
  return api;
}

}

bool SqliteAvailable() { return Sqlite().loaded; }

SqliteStatement::~SqliteStatement() {
  if (statement_ != nullptr) Sqlite().finalize(statement_);
}

SqliteStatement::SqliteStatement(SqliteStatement&& other) noexcept
    : statement_(std::exchange(other.statement_, nullptr)), failed_(other.failed_) {}

SqliteStatement& SqliteStatement::operator=(SqliteStatement&& other) noexcept {
  if (this != &other) {
    if (statement_ != nullptr) Sqlite().finalize(statement_);
    statement_ = std::exchange(other.statement_, nullptr);
    failed_ = other.failed_;
  }
  return *this;
}

void SqliteStatement::BindBlob(int index, std::string_view value) {
  if (statement_ == nullptr) return;
  const Destructor transient = reinterpret_cast<Destructor>(static_cast<std::intptr_t>(-1));
  if (Sqlite().bind_blob(statement_, index, value.empty() ? "" : value.data(), static_cast<int>(value.size()),
                         transient) != kOk) {
    failed_ = true;
  }
}

void SqliteStatement::BindInt(int index, std::int64_t value) {
  if (statement_ != nullptr && Sqlite().bind_int64(statement_, index, value) != kOk) failed_ = true;
}

void SqliteStatement::BindNull(int index) {
  if (statement_ != nullptr && Sqlite().bind_null(statement_, index) != kOk) failed_ = true;
}

bool SqliteStatement::Step() {
  if (statement_ == nullptr || failed_) return false;
  const int result = Sqlite().step(statement_);
  if (result == kRow) return true;
  if (result != kDone) failed_ = true;
  return false;
}

bool SqliteStatement::Run() {
  if (statement_ == nullptr || failed_) return false;
  const int result = Sqlite().step(statement_);
  if (result != kDone && result != kRow) failed_ = true;
  Sqlite().reset(statement_);
  return !failed_;
}

void SqliteStatement::Reset() {
  if (statement_ != nullptr) Sqlite().reset(statement_);
}

bool SqliteStatement::IsNull(int column) const { return Sqlite().column_type(statement_, column) == kNull; }

std::int64_t SqliteStatement::Int(int column) const { return Sqlite().column_int64(statement_, column); }

std::string_view SqliteStatement::Blob(int column) const {
  const void* data = Sqlite().column_blob(statement_, column);
  const int size = Sqlite().column_bytes(statement_, column);
  if (data == nullptr || size <= 0) return {};
  return std::string_view(static_cast<const char*>(data), static_cast<std::size_t>(size));
}

SqliteDb::~SqliteDb() { Close(); }

bool SqliteDb::Open(const std::wstring& path, bool writable, bool create, std::wstring* error) {
  Close();
  if (!Sqlite().loaded) {
    if (error != nullptr) *error = T(L"That file can’t be read.");
    return false;
  }
  const int flags = writable ? (kOpenReadWrite | (create ? kOpenCreate : 0)) : kOpenReadOnly;
  void* db = nullptr;
  const int result = Sqlite().open_v2(WideToUtf8(path).c_str(), &db, flags, nullptr);
  if (result != kOk) {
    if (error != nullptr) {
      *error = db != nullptr ? Utf8ToWide(Sqlite().errmsg(db)) : T(L"That file can’t be read.");
    }
    if (db != nullptr) Sqlite().close(db);
    return false;
  }
  db_ = db;
  Sqlite().busy_timeout(db_, kBusyTimeoutMs);
  return true;
}

void SqliteDb::Close() {
  if (db_ != nullptr) Sqlite().close(db_);
  db_ = nullptr;
}

bool SqliteDb::Exec(const char* sql, std::wstring* error) {
  if (db_ == nullptr) return false;
  char* message = nullptr;
  const int result = Sqlite().exec(db_, sql, nullptr, nullptr, &message);
  if (message != nullptr) {
    if (error != nullptr) *error = Utf8ToWide(message);
    Sqlite().free(message);
  } else if (result != kOk && error != nullptr) {
    *error = LastError();
  }
  return result == kOk;
}

SqliteStatement SqliteDb::Prepare(const char* sql, std::wstring* error) {
  SqliteStatement statement;
  if (db_ == nullptr) return statement;
  void* prepared = nullptr;
  if (Sqlite().prepare_v2(db_, sql, -1, &prepared, nullptr) != kOk) {
    if (error != nullptr) *error = LastError();
    if (prepared != nullptr) Sqlite().finalize(prepared);
    return statement;
  }
  statement.statement_ = prepared;
  return statement;
}

std::wstring SqliteDb::LastError() const { return db_ != nullptr ? Utf8ToWide(Sqlite().errmsg(db_)) : std::wstring(); }

}

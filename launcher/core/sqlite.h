// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_SQLITE_H_
#define ELIXIR_LAUNCHER_CORE_SQLITE_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace elixir::launcher {

bool SqliteAvailable();

class SqliteDb;

class SqliteStatement {
 public:
  SqliteStatement() = default;
  ~SqliteStatement();
  SqliteStatement(SqliteStatement&& other) noexcept;
  SqliteStatement& operator=(SqliteStatement&& other) noexcept;
  SqliteStatement(const SqliteStatement&) = delete;
  SqliteStatement& operator=(const SqliteStatement&) = delete;

  bool valid() const { return statement_ != nullptr; }

  void BindBlob(int index, std::string_view value);
  void BindInt(int index, std::int64_t value);
  void BindNull(int index);

  bool Step();
  bool Run();
  void Reset();
  bool failed() const { return failed_; }

  bool IsNull(int column) const;
  std::int64_t Int(int column) const;
  std::string_view Blob(int column) const;

 private:
  friend class SqliteDb;
  void* statement_ = nullptr;
  bool failed_ = false;
};

class SqliteDb {
 public:
  SqliteDb() = default;
  ~SqliteDb();
  SqliteDb(const SqliteDb&) = delete;
  SqliteDb& operator=(const SqliteDb&) = delete;

  bool Open(const std::wstring& path, bool writable, bool create, std::wstring* error);
  void Close();
  bool open() const { return db_ != nullptr; }

  bool Exec(const char* sql, std::wstring* error = nullptr);
  SqliteStatement Prepare(const char* sql, std::wstring* error = nullptr);
  std::wstring LastError() const;

 private:
  void* db_ = nullptr;
};

}

#endif

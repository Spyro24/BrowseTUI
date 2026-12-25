#pragma once

#include <optional>
#include <string>
#include <utility>

namespace btui::net {

// Network error taxonomy. Every failure the client can report maps to one of
// these so the UI can explain it and tests can rely on it.
enum class ErrorCode {
  None,
  BadUrl,              // malformed or unusable URL
  UnsupportedScheme,   // not http/https (for fetching)
  Dns,                 // name resolution failed
  Connect,             // TCP connection could not be established
  TlsHandshake,        // TLS setup or handshake failed
  TlsCertificate,      // certificate/hostname verification failed
  Timeout,             // connect, idle or total deadline expired
  ConnectionClosed,    // peer closed before the response was complete
  Protocol,            // malformed HTTP
  UnsupportedEncoding, // content/transfer encoding we do not decode
  Decompress,          // gzip/deflate data was corrupt
  TooLarge,            // header or body cap exceeded
  TooManyRedirects,    // redirect limit exceeded
  Io,                  // socket read/write failure
};

struct Error {
  ErrorCode code = ErrorCode::None;
  std::string message;

  bool ok() const { return code == ErrorCode::None; }
};

// bool-like result: holds a value or an Error. Used at module boundaries
// instead of exceptions.
template <typename T>
class Result {
 public:
  Result(T value) : value_(std::move(value)) {}
  Result(Error error) : error_(std::move(error)) {}

  bool ok() const { return error_.code == ErrorCode::None; }
  explicit operator bool() const { return ok(); }
  T& operator*() { return *value_; }
  const T& operator*() const { return *value_; }
  T* operator->() { return &*value_; }
  const T* operator->() const { return &*value_; }
  const Error& error() const { return error_; }

 private:
  std::optional<T> value_;
  Error error_;
};

}  // namespace btui::net

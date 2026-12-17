#pragma once

#include <giraffa/ipc/handle.hxx>

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace giraffa::ipc {

enum class TransportStatus : std::uint8_t {
  Ok = 0,
  Timeout,
  Closed,
  Error,
};

/// Single framed IPC message carrying a FlatBuffers payload and optional
/// out-of-band OS handles (e.g. SHM / DMA-BUF handles referenced by index).
struct Packet {
  std::vector<std::uint8_t> payload;
  std::vector<OsHandle> handles;
};

/// Bidirectional framed packet channel (client or accepted server connection).
/// Concrete implementations live behind this HAL (POSIX AF_UNIX, custom kernel IPC, in-memory).
class ITransportChannel {
public:
  virtual ~ITransportChannel() = default;

  [[nodiscard]] virtual TransportStatus send(Packet &&packet) = 0;

  /// Receives the next packet.
  /// `timeout_ms`: < 0 blocks indefinitely, 0 polls without blocking, > 0 waits up to N ms.
  [[nodiscard]] virtual TransportStatus recv(Packet &out_packet,
                                             std::int32_t timeout_ms = -1) = 0;

  [[nodiscard]] virtual bool is_open() const noexcept = 0;
  virtual void close() noexcept = 0;
};

/// Listening endpoint accepting incoming client channels.
class ITransportServer {
public:
  virtual ~ITransportServer() = default;

  /// Accepts a new client channel or returns nullptr on timeout/close.
  [[nodiscard]] virtual std::unique_ptr<ITransportChannel>
  accept(std::int32_t timeout_ms = -1) = 0;

  virtual void close() noexcept = 0;
};

struct TransportPair {
  std::unique_ptr<ITransportChannel> client;
  std::unique_ptr<ITransportChannel> server;
};

/// Creates a connected pair of thread-safe in-memory channels (zero OS dependencies).
[[nodiscard]] TransportPair create_in_memory_transport_pair();

} // namespace giraffa::ipc

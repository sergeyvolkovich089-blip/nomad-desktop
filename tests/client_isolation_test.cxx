// Multi-client isolation: per-connection surface id ranges, ownership checks
// and direct (non-broadcast) replies.
#include <giraffa/display.hxx>
#include <giraffa/ipc/shared_memory.hxx>
#include <giraffa/ipc/transport.hxx>
#include <giraffa/protocol/codec.hxx>
#include <giraffa/raster.hxx>

#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace giraffa;

void require(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "[FAIL] line " << line << ": " << expr << '\n';
    std::exit(1);
  }
}

#define CHECK(expr) require((expr), #expr, __LINE__)

struct Client {
  raster::ClientId id = 0;
  std::unique_ptr<ipc::ITransportChannel> server_end;
  std::unique_ptr<display::Connection> conn;
  std::vector<display::Surface> surfaces;
  std::vector<display::ErrorInfo> errors;
  std::size_t welcomes = 0;
};

/// One RasterEngine serving several in-memory connections, routed like main.cxx.
struct Server {
  std::shared_ptr<ipc::ISharedMemoryAllocator> shm =
      ipc::create_in_memory_shm_allocator();
  raster::RasterEngine engine{shm};
  std::map<raster::ClientId, Client> clients;
  std::size_t broadcasts = 0;

  Client &connect(raster::ClientId id) {
    auto pair = ipc::create_in_memory_transport_pair();
    Client c;
    c.id = id;
    c.server_end = std::move(pair.server);
    c.conn = std::make_unique<display::Connection>(std::move(pair.client), shm);
    auto &ref = clients.emplace(id, std::move(c)).first->second;
    ref.conn->callbacks().on_error = [&ref](const display::ErrorInfo &e) {
      ref.errors.push_back(e);
    };
    ref.conn->callbacks().on_welcome = [&ref](const display::WelcomeInfo &) {
      ++ref.welcomes;
    };
    return ref;
  }

  void route(raster::RoutedPacket &&rp) {
    raster::ClientId to = rp.destination_client;
    if (to == 0 && rp.destination_surface != 0) {
      to = raster::client_of_surface(rp.destination_surface);
    }
    if (to == 0) {
      ++broadcasts;
      for (auto &[cid, c] : clients) {
        ipc::Packet copy;
        copy.payload = rp.packet.payload;
        CHECK(c.server_end->send(std::move(copy)) == ipc::TransportStatus::Ok);
      }
      return;
    }
    auto it = clients.find(to);
    CHECK(it != clients.end());
    CHECK(it->second.server_end->send(std::move(rp.packet)) ==
          ipc::TransportStatus::Ok);
  }

  /// Server handles everything queued, then every client dispatches.
  void pump() {
    for (auto &[cid, c] : clients) {
      ipc::Packet pkt;
      std::vector<raster::RoutedPacket> out;
      while (c.server_end->recv(pkt, 0) == ipc::TransportStatus::Ok) {
        (void)engine.handle_client_packet_routed(std::move(pkt), out, 0, cid);
      }
      for (auto &rp : out) {
        route(std::move(rp));
      }
    }
    for (auto &[cid, c] : clients) {
      c.conn->dispatch_pending();
    }
  }

  void hello(Client &c) {
    flatbuffers::FlatBufferBuilder b(64);
    const auto name = b.CreateString("client-" + std::to_string(c.id));
    const auto h = protocol::CreateHello(b, protocol::kProtocolVersion, name, 0);
    CHECK(c.conn->send_client_envelope(b, protocol::ClientMessage::Hello,
                                       h.Union()) == ipc::TransportStatus::Ok);
    pump();
  }

  raster::SurfaceId create(Client &c, std::string title) {
    auto s = c.conn->create_document_surface(200, 100, title);
    CHECK(s.has_value());
    const auto id = s->id();
    c.surfaces.push_back(std::move(*s));
    pump();
    return id;
  }
};

void test_distinct_ranges_and_direct_welcome() {
  std::cout << "1) Each connection gets its own surface id range...\n";
  Server srv;
  auto &a = srv.connect(1);
  auto &b = srv.connect(2);
  srv.hello(a);
  srv.hello(b);
  // Welcome went only to its own connection (no broadcast).
  CHECK(a.welcomes == 1 && b.welcomes == 1);
  CHECK(srv.broadcasts == 0);

  const auto sa = srv.create(a, "A");
  const auto sb = srv.create(b, "B");
  CHECK(sa != sb);
  CHECK(sa == raster::surface_id_base(1) + 1);
  CHECK(sb == raster::surface_id_base(2) + 1);
  CHECK(raster::client_of_surface(sa) == 1);
  CHECK(raster::client_of_surface(sb) == 2);
  CHECK(srv.engine.find_window(sa) != nullptr);
  CHECK(srv.engine.find_window(sb) != nullptr);
  CHECK(a.errors.empty() && b.errors.empty());
  std::cout << "   [PASS] ids " << std::hex << sa << " / " << sb << std::dec
            << ", Welcome delivered directly\n";
}

void test_foreign_surface_rejected() {
  std::cout << "2) A client cannot touch another client's surface...\n";
  Server srv;
  auto &a = srv.connect(1);
  auto &b = srv.connect(2);
  srv.hello(a);
  srv.hello(b);
  const auto sa = srv.create(a, "Victim");

  // Client B forges a SetSurfaceTitle for A's surface.
  {
    flatbuffers::FlatBufferBuilder fb(64);
    const auto t = fb.CreateString("pwned");
    const auto req = protocol::CreateSetSurfaceTitle(fb, sa, t);
    CHECK(b.conn->send_client_envelope(
              fb, protocol::ClientMessage::SetSurfaceTitle, req.Union()) ==
          ipc::TransportStatus::Ok);
  }
  // …and a DestroySurface.
  {
    flatbuffers::FlatBufferBuilder fb(64);
    const auto req = protocol::CreateDestroySurface(fb, sa);
    CHECK(b.conn->send_client_envelope(
              fb, protocol::ClientMessage::DestroySurface, req.Union()) ==
          ipc::TransportStatus::Ok);
  }
  srv.pump();
  CHECK(b.errors.size() == 2);
  CHECK(b.errors[0].code == protocol::ProtocolErrorCode::InvalidSurface);
  CHECK(a.errors.empty()); // errors are not broadcast to the victim
  const auto *win = srv.engine.find_window(sa);
  CHECK(win != nullptr);
  CHECK(win->title == "Victim");

  // Creating a surface outside its own range is rejected too.
  {
    flatbuffers::FlatBufferBuilder fb(64);
    const protocol::Size size(10, 10);
    const auto req = protocol::CreateCreateSurface(
        fb, raster::surface_id_base(1) + 77, protocol::SurfaceMode::Document,
        protocol::SurfaceRole::Toplevel, &size);
    CHECK(b.conn->send_client_envelope(
              fb, protocol::ClientMessage::CreateSurface, req.Union()) ==
          ipc::TransportStatus::Ok);
  }
  srv.pump();
  CHECK(b.errors.size() == 3);
  CHECK(srv.engine.find_window(raster::surface_id_base(1) + 77) == nullptr);

  // The owner can still use its surface.
  CHECK(a.surfaces[0].set_title("Renamed") == ipc::TransportStatus::Ok);
  srv.pump();
  CHECK(a.errors.empty());
  CHECK(srv.engine.find_window(sa)->title == "Renamed");
  std::cout << "   [PASS] foreign title/destroy/create rejected, owner unaffected\n";
}

void test_in_process_client_zero_unrestricted() {
  std::cout << "3) Client 0 (in-process) keeps legacy ids from 1...\n";
  Server srv;
  auto &z = srv.connect(0);
  srv.hello(z);
  const auto sid = srv.create(z, "Legacy");
  CHECK(sid == 1);
  CHECK(z.errors.empty());
  std::cout << "   [PASS] legacy range\n";
}

} // namespace

int main() {
  test_distinct_ranges_and_direct_welcome();
  test_foreign_surface_rejected();
  test_in_process_client_zero_unrestricted();
  std::cout << "All client isolation tests passed.\n";
  return 0;
}

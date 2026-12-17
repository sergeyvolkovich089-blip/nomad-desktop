#include <giraffa/protocol/codec.hxx>
#include <giraffa/wm/wm_thread.hxx>

#include <chrono>
#include <utility>

namespace giraffa::wm {

WindowManagerThread::WindowManagerThread(
    raster::RectF workarea,
    std::shared_ptr<ipc::ISharedMemoryAllocator> shm_allocator)
    : m_InitialWorkarea(workarea), m_ShmAllocator(std::move(shm_allocator)),
      m_InputQueue(workarea.width, workarea.height) {}

WindowManagerThread::~WindowManagerThread() { stop(); }

void WindowManagerThread::start() {
  std::lock_guard lock(m_Mutex);
  if (m_Running) {
    return;
  }
  m_StopRequested = false;
  m_Running = true;
  m_Thread = std::thread(&WindowManagerThread::thread_main, this);
}

void WindowManagerThread::stop() {
  {
    std::lock_guard lock(m_Mutex);
    if (!m_Running) {
      return;
    }
    m_StopRequested = true;
  }
  m_Cv.notify_all();
  if (m_Thread.joinable()) {
    m_Thread.join();
  }
  std::lock_guard lock(m_Mutex);
  m_Running = false;
  m_Commands.clear();
  m_IncomingPackets.clear();
}

void WindowManagerThread::post_input(input::InputEvent event) {
  m_InputQueue.push(std::move(event));
  {
    std::lock_guard lock(m_Mutex);
    m_HasPendingWork = true;
  }
  m_Cv.notify_one();
}

void WindowManagerThread::post_client_packet(ipc::Packet packet,
                                             raster::ClientId client) {
  {
    std::lock_guard lock(m_Mutex);
    m_IncomingPackets.push_back(IncomingPacket{client, std::move(packet)});
    m_HasPendingWork = true;
  }
  m_Cv.notify_one();
}

void WindowManagerThread::post_command(
    std::function<void(raster::RasterEngine &, WindowManager &)> fn) {
  {
    std::lock_guard lock(m_Mutex);
    m_Commands.push_back(std::move(fn));
    m_HasPendingWork = true;
  }
  m_Cv.notify_one();
}

void WindowManagerThread::post_tick(float dt_sec) {
  {
    std::lock_guard lock(m_Mutex);
    m_PendingTickDt += std::max(0.0f, dt_sec);
    m_HasPendingWork = true;
  }
  m_Cv.notify_one();
}

void WindowManagerThread::wait_idle() {
  std::unique_lock lock(m_Mutex);
  m_IdleCv.wait(lock, [this]() {
    return !m_Busy && !m_HasPendingWork && m_Commands.empty() &&
           m_IncomingPackets.empty() && m_PendingTickDt <= 0.0f;
  });
}

std::shared_ptr<const WmFrameSnapshot>
WindowManagerThread::latest_frame() const {
  std::lock_guard lock(m_OutMutex);
  return m_LatestFrame;
}

std::vector<raster::RoutedPacket> WindowManagerThread::drain_outgoing_packets() {
  std::lock_guard lock(m_OutMutex);
  std::vector<raster::RoutedPacket> out;
  out.swap(m_OutgoingPackets);
  return out;
}

void WindowManagerThread::publish_frame(WindowManager &wm) {
  auto dl = std::make_shared<raster::DisplayList>();
  wm.render_frame(*dl);

  auto snap = std::make_shared<WmFrameSnapshot>();
  snap->frame_id = ++m_FrameSeq;
  snap->display_list = std::move(dl);
  snap->cursor = wm.scene().effective_cursor();
  snap->animating = wm.is_animating();

  std::lock_guard lock(m_OutMutex);
  m_LatestFrame = std::move(snap);
}

void WindowManagerThread::thread_main() {
  raster::RasterEngine engine(m_ShmAllocator);
  WindowManager wm(engine.scene(), m_InitialWorkarea);

  while (true) {
    std::deque<std::function<void(raster::RasterEngine &, WindowManager &)>>
        cmds;
    std::deque<IncomingPacket> pkts;
    float tick_dt = 0.0f;

    {
      std::unique_lock lock(m_Mutex);
      m_Cv.wait(lock, [this]() {
        return m_StopRequested || m_HasPendingWork || !m_Commands.empty() ||
               !m_IncomingPackets.empty() || m_PendingTickDt > 0.0f;
      });
      if (m_StopRequested && !m_HasPendingWork && m_Commands.empty() &&
          m_IncomingPackets.empty()) {
        break;
      }
      cmds.swap(m_Commands);
      pkts.swap(m_IncomingPackets);
      tick_dt = std::exchange(m_PendingTickDt, 0.0f);
      m_HasPendingWork = false;
      m_Busy = true;
    }

    std::vector<raster::RoutedPacket> out_packets;

    // 1) Process incoming Giraffa IPC packets
    for (auto &[client, pkt] : pkts) {
      // Capture surface creation so WM manages new Giraffa windows automatically
      std::optional<raster::SurfaceId> maybe_created;
      if (const auto *env = protocol::decode_client_envelope(pkt.payload);
          env && env->payload_type() == protocol::ClientMessage::CreateSurface) {
        if (const auto *cs = env->payload_as_CreateSurface()) {
          maybe_created = cs->surface_id();
        }
      }

      const bool ok = engine.handle_client_packet_routed(
          std::move(pkt), out_packets, 0, client);
      if (ok && maybe_created.has_value()) {
        wm.manage_window(*maybe_created);
      }
    }

    // 2) Execute custom WM commands
    for (auto &fn : cmds) {
      if (fn) {
        fn(engine, wm);
      }
    }

    // 2b) Packets queued by commands (state snapshot requests, mode changes)
    engine.drain_pending_outgoing(out_packets);

    // 3) Drain coalesced OS-agnostic input events through WindowManager
    const auto inputs = m_InputQueue.drain();
    for (const auto &ev : inputs) {
      const auto scene_evs = wm.process_input(ev);
      engine.emit_scene_events(scene_evs, out_packets);
    }

    // 4) Step spring animations & effects
    if (tick_dt > 0.0f) {
      (void)wm.tick(tick_dt);
    }

    // 5) Publish immutable frame snapshot & outgoing packets
    publish_frame(wm);
    if (!out_packets.empty()) {
      std::lock_guard olock(m_OutMutex);
      for (auto &rp : out_packets) {
        m_OutgoingPackets.push_back(std::move(rp));
      }
    }

    {
      std::lock_guard lock(m_Mutex);
      m_Busy = false;
      if (!m_HasPendingWork && m_Commands.empty() &&
          m_IncomingPackets.empty() && m_PendingTickDt <= 0.0f) {
        m_IdleCv.notify_all();
      }
    }
  }
}

} // namespace giraffa::wm

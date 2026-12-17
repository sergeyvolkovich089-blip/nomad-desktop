#pragma once

#include <giraffa/input/events.hxx>
#include <giraffa/input/input_source.hxx>
#include <giraffa/ipc/shared_memory.hxx>
#include <giraffa/raster/display_list.hxx>
#include <giraffa/raster/raster_engine.hxx>
#include <giraffa/wm/window_manager.hxx>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace giraffa::wm {

/// Immutable composited frame published by WindowManagerThread to the GPU render thread.
/// Allows the Vulkan/VSync thread to present at full refresh rate without locking WM logic.
struct WmFrameSnapshot {
  std::uint64_t frame_id = 0;
  std::shared_ptr<const raster::DisplayList> display_list;
  input::CursorShape cursor = input::CursorShape::Default;
  bool animating = false;
};

/// Dedicated system thread running RasterEngine + CompositorScene + WindowManager.
/// Receives OS-agnostic InputEvents, Giraffa IPC packets, and arbitrary WM commands
/// via thread-safe queues and publishes immutable WmFrameSnapshots for the renderer.
class WindowManagerThread {
public:
  explicit WindowManagerThread(
      raster::RectF workarea = raster::RectF{0.0f, 0.0f, 1280.0f, 720.0f},
      std::shared_ptr<ipc::ISharedMemoryAllocator> shm_allocator = nullptr);
  ~WindowManagerThread();

  WindowManagerThread(const WindowManagerThread &) = delete;
  WindowManagerThread &operator=(const WindowManagerThread &) = delete;

  void start();
  void stop();

  /// Submits a normalized OS-agnostic InputEvent (thread-safe, coalesced).
  void post_input(input::InputEvent event);

  /// Submits an incoming Giraffa IPC client packet (thread-safe).
  /// `client` is the sending connection (0 = trusted in-process client);
  /// it limits which surfaces the packet may reference.
  void post_client_packet(ipc::Packet packet, raster::ClientId client = 0);

  /// Runs a custom command on the WM thread with direct access to RasterEngine & WindowManager
  /// (e.g. registering a Desktop RasterWorker, Wayland window, or loading a theme/font).
  void post_command(
      std::function<void(raster::RasterEngine &, WindowManager &)> fn);

  /// Requests an explicit animation tick + frame publish (useful in tests or VSync-driven loops).
  void post_tick(float dt_sec);

  /// Blocks until all previously posted inputs/commands/ticks are processed.
  void wait_idle();

  /// Returns the latest immutable WmFrameSnapshot published by the WM thread.
  [[nodiscard]] std::shared_ptr<const WmFrameSnapshot> latest_frame() const;

  /// Drains outgoing server packets (ConfigureSurface, UiEvent, PresentationDropped, etc.).
  [[nodiscard]] std::vector<raster::RoutedPacket> drain_outgoing_packets();

private:
  void thread_main();
  void publish_frame(WindowManager &wm);

  raster::RectF m_InitialWorkarea;
  std::shared_ptr<ipc::ISharedMemoryAllocator> m_ShmAllocator;

  input::InputQueue m_InputQueue;

  std::mutex m_Mutex;
  std::condition_variable m_Cv;
  std::condition_variable m_IdleCv;
  std::deque<std::function<void(raster::RasterEngine &, WindowManager &)>>
      m_Commands;
  struct IncomingPacket {
    raster::ClientId client = 0;
    ipc::Packet packet;
  };
  std::deque<IncomingPacket> m_IncomingPackets;
  float m_PendingTickDt = 0.0f;
  bool m_HasPendingWork = false;
  bool m_Running = false;
  bool m_StopRequested = false;
  bool m_Busy = false;

  mutable std::mutex m_OutMutex;
  std::shared_ptr<const WmFrameSnapshot> m_LatestFrame;
  std::vector<raster::RoutedPacket> m_OutgoingPackets;
  std::uint64_t m_FrameSeq = 0;

  std::thread m_Thread;
};

} // namespace giraffa::wm

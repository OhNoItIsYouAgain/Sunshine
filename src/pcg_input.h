/**
 * @file src/pcg_input.h
 * @brief Local controller transport for the Private Cloud Gaming host router.
 */
#pragma once

// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
  // platform includes
  #include <windows.h>
#endif

namespace pcg {
  /** @brief One complete controller snapshot, including physical presence. */
  struct snapshot_t {
    std::string device;  ///< SHA256 of the paired client's certificate identity.
    std::uint8_t pad {};  ///< Zero-based controller number reported by Moonlight.
    bool present {};  ///< Physical controller presence, independent of idle controls.
    std::uint32_t buttons {};  ///< SDL positional button mask.
    std::array<std::int16_t, 4> sticks {};  ///< SDL stick coordinates, positive Y down.
    std::array<std::uint8_t, 2> triggers {};  ///< Trigger axes.
    std::uint16_t sensors {};  ///< Bit zero is gyro, bit one is acceleration.
    std::array<float, 3> gyro {};  ///< Angular velocity in rad/s.
    std::array<float, 3> accel {0, 9.80665F, 0};  ///< Acceleration in m/s squared.

    /** @brief One contact on the emulated DS4 touch surface. */
    struct touch_t {
      std::uint8_t id {};  ///< Contact identifier.
      bool active {};  ///< Contact presence.
      std::uint16_t x {}, y {};  ///< DS4 coordinates.
    };

    std::array<touch_t, 2> touches {};  ///< Current contacts.
  };

  /**
   * @brief Encode a bounded PCI1 local message with explicit little-endian fields.
   * @param state Complete controller snapshot.
   * @param sequence Monotonically increasing transport sequence.
   * @return Fixed-size local protocol message.
   */
  inline std::array<std::uint8_t, 160> encode(const snapshot_t &state, std::uint64_t sequence) {
    std::array<std::uint8_t, 160> bytes {};
    std::copy_n("PCI1", 4, bytes.begin());
    bytes[4] = 1;
    bytes[5] = 1;
    bytes[6] = state.pad;
    bytes[7] = state.present ? 1 : 0;
    auto put = [&](std::size_t offset, std::uint64_t value, std::size_t size) {
      for (std::size_t i = 0; i < size; ++i) {
        bytes[offset + i] = std::uint8_t(value >> (i * 8));
      }
    };
    put(8, sequence, 8);
    std::copy_n(state.device.begin(), std::min<std::size_t>(state.device.size(), 64), bytes.begin() + 16);
    put(80, state.buttons, 4);
    for (std::size_t i = 0; i < 4; ++i) {
      put(84 + i * 2, std::uint16_t(state.sticks[i]), 2);
    }
    bytes[92] = state.triggers[0];
    bytes[93] = state.triggers[1];
    put(94, state.sensors, 2);
    for (std::size_t i = 0; i < 3; ++i) {
      put(96 + i * 4, std::bit_cast<std::uint32_t>(state.gyro[i]), 4);
      put(108 + i * 4, std::bit_cast<std::uint32_t>(state.accel[i]), 4);
    }
    for (std::size_t i = 0; i < 2; ++i) {
      auto offset = 120 + i * 8;
      bytes[offset] = state.touches[i].id;
      bytes[offset + 1] = state.touches[i].active ? 1 : 0;
      put(offset + 2, state.touches[i].x, 2);
      put(offset + 4, state.touches[i].y, 2);
    }
    return bytes;
  }

  /**
   * @brief Normalize Moonlight's positional button flags to SDL indices.
   * @param flags Moonlight button bitmask.
   * @return SDL positional bitmask consumed by the host router.
   */
  inline std::uint32_t buttons(std::uint32_t flags) {
    constexpr std::array<std::uint32_t, 21> masks {
      0x1000,
      0x2000,
      0x4000,
      0x8000,
      0x20,
      0x400,
      0x10,
      0x40,
      0x80,
      0x100,
      0x200,
      1,
      2,
      4,
      8,
      0x200000,
      0x10000,
      0x20000,
      0x40000,
      0x80000,
      0x100000
    };
    std::uint32_t result = 0;
    for (std::size_t i = 0; i < masks.size(); ++i) {
      if (flags & masks[i]) {
        result |= 1U << i;
      }
    }
    return result;
  }

  /** @brief Single bounded pipe writer shared by all authenticated streaming clients. */
  class broker_t {
  public:
    /** @brief Start the local pipe writer. */
    broker_t():
        worker_([this] {
          run();
        }) {}

    /** @brief Stop the writer without blocking the streaming input executor. */
    ~broker_t() {
      stopping_ = true;
      ready_.notify_all();
      worker_.join();
    }

    /**
     * @brief Update one source and wake the sender.
     * @param device Stable certificate digest.
     * @param pad Client-relative controller number.
     * @param update Callback updating the complete cached snapshot.
     */
    template<class Update>
    void update(const std::string &device, int pad, Update update) {
      if (pad < 0 || pad >= 8) {
        return;
      }
      std::lock_guard lock(mutex_);
      const auto key = device + ":" + std::to_string(pad);
      if (!sources_.contains(key) && sources_.size() >= 64) {
        return;
      }
      auto &state = sources_[key];
      state.device = device;
      state.pad = std::uint8_t(pad);
      update(state);
      dirty_ = true;
      ready_.notify_all();
    }

    /**
     * @brief Mark one disconnected stream's physical controllers absent.
     * @param device Paired-client certificate digest.
     */
    void disconnect(const std::string &device) {
      std::lock_guard lock(mutex_);
      for (auto &[key, state] : sources_) {
        if (state.device == device) {
          state.present = false;
          state.buttons = 0;
          state.touches = {};
        }
      }
      dirty_ = true;
      ready_.notify_all();
    }

    /** @brief Return the process-wide writer. @return Shared broker. */
    static broker_t &instance() {
      static broker_t broker;
      return broker;
    }
#ifdef SUNSHINE_TESTS
    /** @brief Copy cached snapshots for regression assertions. @return Sources by identity and pad. */
    std::map<std::string, snapshot_t> snapshots_for_test() {
      std::lock_guard lock(mutex_);
      return sources_;
    }
#endif

  private:
    std::mutex mutex_;  ///< Protects cached source snapshots.
    std::condition_variable ready_;  ///< Wakes the sender for changes or heartbeat.
    std::map<std::string, snapshot_t> sources_;  ///< Bounded input-source cache.
    std::atomic<bool> stopping_ {};  ///< Shutdown request.
    bool dirty_ {};  ///< A source changed since the previous send.
    std::thread worker_;  ///< Owns pipe I/O; never the video or input thread.

    /** @brief Write snapshots and 100 ms liveness heartbeats over a local-only named pipe. */
    void run() {
#ifdef _WIN32
      HANDLE pipe = INVALID_HANDLE_VALUE;
      std::uint64_t sequence = 0;
      while (!stopping_) {
        std::map<std::string, snapshot_t> states;
        {
          std::unique_lock lock(mutex_);
          ready_.wait_for(lock, std::chrono::milliseconds(100), [&] {
            return dirty_ || stopping_;
          });
          if (stopping_) {
            break;
          }
          states = sources_;
          dirty_ = false;
        }
        if (states.empty()) {
          continue;
        }
        if (pipe == INVALID_HANDLE_VALUE) {
          const wchar_t *name = _wgetenv(L"PCG_INPUT_PIPE");
          if (!name) {
            name = L"\\\\.\\pipe\\PrivateCloudGaming-controller-input-v1";
          }
          if (!std::wstring(name).starts_with(L"\\\\.\\pipe\\PrivateCloudGaming-")) {
            return;
          }
          pipe = CreateFileW(name, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
          if (pipe == INVALID_HANDLE_VALUE) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
          }
        }
        for (const auto &[id, state] : states) {
          auto bytes = encode(state, ++sequence);
          OVERLAPPED operation {};
          operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
          DWORD written = 0;
          bool done = operation.hEvent && WriteFile(pipe, bytes.data(), DWORD(bytes.size()), &written, &operation);
          if (!done && operation.hEvent && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(operation.hEvent, 100) == WAIT_OBJECT_0) {
              done = GetOverlappedResult(pipe, &operation, &written, FALSE);
            } else {
              CancelIoEx(pipe, &operation);
              WaitForSingleObject(operation.hEvent, INFINITE);
            }
          }
          if (operation.hEvent) {
            CloseHandle(operation.hEvent);
          }
          if (!done || written != bytes.size()) {
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
            break;
          }
        }
      }
      if (pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe);
      }
#endif
    }
  };

  /** @brief A paired client's sources, multiplexed into the common local writer. */
  class client_t {
  public:
    /** @brief Bind a client to its certificate digest. @param identity Stable SHA256 identity. */
    explicit client_t(std::string identity):
        identity_(std::move(identity)) {}

    /** @brief Destroy the client after the input owner has called reset(). */
    ~client_t() = default;

    /** @brief Release this client's input on transport disconnect. */
    void reset() {
      broker_t::instance().disconnect(identity_);
    }

    /**
     * @brief Update a controller's physical presence.
     * @param pad Client-relative controller number.
     * @param present Whether Moonlight reports the controller connected.
     */
    void presence(int pad, bool present) {
      broker_t::instance().update(identity_, pad, [&](auto &s) {
        if (present && !s.present) {
          auto device = s.device;
          auto index = s.pad;
          s = {};
          s.device = device;
          s.pad = index;
        }
        s.present = present;
        if (!present) {
          s.buttons = 0;
          s.sticks = {};
          s.triggers = {};
          s.sensors = 0;
          s.gyro = {};
          s.touches = {};
        }
      });
    }

    /**
     * @brief Cache controls decoded from a standard Moonlight packet.
     * @param pad Client-relative controller number.
     * @param present Active-controller mask bit.
     * @param flags Moonlight button flags.
     * @param lt Left trigger.
     * @param rt Right trigger.
     * @param lx Left stick X.
     * @param ly Left stick Y, positive up.
     * @param rx Right stick X.
     * @param ry Right stick Y, positive up.
     */
    void controls(int pad, bool present, std::uint32_t flags, std::uint8_t lt, std::uint8_t rt, std::int16_t lx, std::int16_t ly, std::int16_t rx, std::int16_t ry) {
      presence(pad, present);
      if (!present) {
        return;
      }
      broker_t::instance().update(identity_, pad, [&](auto &s) {
        s.buttons = buttons(flags);
        s.triggers = {lt, rt};
        s.sticks = {lx, std::int16_t(std::clamp(-int(ly), -32768, 32767)), rx, std::int16_t(std::clamp(-int(ry), -32768, 32767))};
      });
    }

    /**
     * @brief Cache motion decoded from a standard Moonlight packet.
     * @param pad Client-relative controller number.
     * @param type One for accelerometer, two for gyro.
     * @param x X component in protocol units.
     * @param y Y component in protocol units.
     * @param z Z component in protocol units.
     */
    void motion(int pad, int type, float x, float y, float z) {
      if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
        return;
      }
      broker_t::instance().update(identity_, pad, [&](auto &s) {
        if (type == 1) {
          s.accel = {x, y, z};
          s.sensors |= 2;
        }
        if (type == 2) {
          constexpr float rad = 0.017453292519943295F;
          s.gyro = {x * rad, y * rad, z * rad};
          s.sensors |= 1;
        }
      });
    }

    /**
     * @brief Cache up to two touch contacts using the standard Moonlight events.
     * @param pad Client-relative controller number.
     * @param event Protocol touch event type.
     * @param pointer Client pointer identifier.
     * @param x Normalized horizontal position.
     * @param y Normalized vertical position.
     */
    void touch(int pad, int event, std::uint32_t pointer, float x, float y) {
      if (!std::isfinite(x) || !std::isfinite(y)) {
        return;
      }
      broker_t::instance().update(identity_, pad, [&](auto &s) {
        if (event == 7) {
          s.touches = {};
          return;
        }
        auto found = std::find_if(s.touches.begin(), s.touches.end(), [&](const auto &t) {
          return t.active && t.id == (pointer & 127);
        });
        if (event == 2 || event == 4) {
          if (found != s.touches.end()) {
            found->active = false;
          }
          return;
        }
        if (event != 1 && event != 3) {
          return;
        }
        if (found == s.touches.end()) {
          found = std::find_if(s.touches.begin(), s.touches.end(), [](const auto &t) {
            return !t.active;
          });
        }
        if (found == s.touches.end()) {
          return;
        }
        *found = {std::uint8_t(pointer & 127), true, std::uint16_t(std::clamp(x, 0.0F, 1.0F) * 1919), std::uint16_t(std::clamp(y, 0.0F, 1.0F) * 943)};
      });
    }

  private:
    std::string identity_;  ///< Paired-client certificate digest.
  };
}  // namespace pcg

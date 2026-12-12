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
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>

#ifdef _WIN32
  // platform includes
  #include <windows.h>
#endif

namespace pcg {
  /** @brief Router feedback addressed to one paired client's local controller. */
  struct feedback_t {
    std::string device;  ///< Paired-client digest, never a game-visible slot.
    std::uint8_t pad {};  ///< Zero-based physical controller number.
    std::uint64_t sequence {}, input_sequence {};  ///< Feedback ordering and originating input watermark.
    std::uint16_t low {}, high {};  ///< Full-range low and high frequency motor intensities.
  };

  /** @brief Decode bounded PCF1 feedback. @param bytes Local message. @return Validated command, if any. */
  inline std::optional<feedback_t> decode_feedback(std::span<const std::uint8_t> bytes) {
    if (bytes.size() != 160 || !std::equal(bytes.begin(), bytes.begin() + 4, "PCF1") || bytes[4] != 1 || bytes[5] != 2 || bytes[6] > 7 || bytes[7]) {
      return {};
    }
    auto number = [&](std::size_t offset, std::size_t size) {
      std::uint64_t value = 0;
      for (std::size_t i = 0; i < size; ++i) {
        value |= std::uint64_t(bytes[offset + i]) << (i * 8);
      }
      return value;
    };
    feedback_t result;
    result.pad = bytes[6];
    result.sequence = number(8, 8);
    result.input_sequence = number(88, 8);
    result.low = std::uint16_t(number(80, 2));
    result.high = std::uint16_t(number(82, 2));
    if (!result.sequence || !result.input_sequence) {
      return {};
    }
    for (std::size_t i = 16; i < 80; ++i) {
      const auto c = char(bytes[i]);
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
        return {};
      }
      result.device += c;
    }
    for (std::size_t i = 84; i < bytes.size(); ++i) {
      if ((i < 88 || i >= 96) && bytes[i]) {
        return {};
      }
    }
    return result;
  }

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
    bytes[136] = 1;  // This adapter can drain PCF1 feedback on the duplex pipe.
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
    /** @brief A nonblocking delivery into the stream's standard Moonlight feedback queue. */
    using feedback_sink_t = std::function<void(int, std::uint16_t, std::uint16_t)>;

    /** @brief Bind or resume a stream. @param device Client digest. @param sink Current stream queue callback. */
    void bind_feedback(const std::string &device, feedback_sink_t sink) {
      std::lock_guard lock(mutex_);
      if (!feedback_.contains(device) && feedback_.size() >= 64) {
        return;
      }
      auto &binding = feedback_[device];
      stop_feedback(binding);
      binding = {};
      binding.sink = std::move(sink);
      binding.minimum_inputs.fill(sequence_ + 1);
    }

    /** @brief Deliver validated feedback only to the current stream incarnation.
     * @param command Router command. @return Whether the target and watermarks were accepted.
     */
    bool feedback(const feedback_t &command) {
      std::lock_guard lock(mutex_);
      auto binding = feedback_.find(command.device);
      auto source = sources_.find(command.device + ":" + std::to_string(command.pad));
      if (command.pad >= 8 || binding == feedback_.end() || !binding->second.sink || source == sources_.end() || !source->second.present || command.input_sequence < binding->second.minimum_inputs[command.pad] || command.input_sequence > sent_sequences_[source->first] || command.sequence <= binding->second.sequences[command.pad]) {
        return false;
      }
      auto &target = binding->second;
      target.sequences[command.pad] = command.sequence;
      target.sink(command.pad, command.low, command.high);
      target.active[command.pad] = command.low || command.high;
      target.updated[command.pad] = std::chrono::steady_clock::now();
      return true;
    }

    /** @brief Stop motors after lost router feedback. @param now Current monotonic time. */
    void expire_feedback(std::chrono::steady_clock::time_point now) {
      std::lock_guard lock(mutex_);
      for (auto &[device, binding] : feedback_) {
        for (int pad = 0; pad < 8; ++pad) {
          if (binding.active[pad] && now - binding.updated[pad] >= std::chrono::milliseconds(300)) {
            binding.sink(pad, 0, 0);
            binding.active[pad] = false;
          }
        }
      }
    }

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
      const auto was_present = state.present;
      update(state);
      if (state.present != was_present) {
        auto binding = feedback_.find(device);
        if (binding != feedback_.end()) {
          binding->second.minimum_inputs[pad] = sequence_ + 1;
        }
      }
      if (!state.present) {
        auto binding = feedback_.find(device);
        if (binding != feedback_.end() && binding->second.active[pad]) {
          binding->second.sink(pad, 0, 0);
          binding->second.active[pad] = false;
        }
      }
      dirty_ = true;
      ready_.notify_all();
    }

    /**
     * @brief Mark one disconnected stream's physical controllers absent.
     * @param device Paired-client certificate digest.
     */
    void disconnect(const std::string &device) {
      std::lock_guard lock(mutex_);
      if (auto binding = feedback_.find(device); binding != feedback_.end()) {
        stop_feedback(binding->second);
        feedback_.erase(binding);
      }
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

    /** @brief Record a sent snapshot without pipe I/O. @param device Digest. @param pad Controller. @return Input watermark. */
    std::uint64_t sent_for_test(const std::string &device, int pad) {
      std::lock_guard lock(mutex_);
      return sent_sequences_[device + ":" + std::to_string(pad)] = ++sequence_;
    }
#endif

  private:
    std::mutex mutex_;  ///< Protects cached source snapshots.
    std::condition_variable ready_;  ///< Wakes the sender for changes or heartbeat.
    std::map<std::string, snapshot_t> sources_;  ///< Bounded input-source cache.
    std::atomic<bool> stopping_ {};  ///< Shutdown request.
    bool dirty_ {};  ///< A source changed since the previous send.

    /** @brief One active stream's feedback binding and watchdog state. */
    struct feedback_binding_t {
      feedback_sink_t sink;  ///< Raises standard Sunshine feedback messages without transport I/O.
      std::array<std::uint64_t, 8> minimum_inputs {};  ///< Rejects commands queued before bind/resume or physical replacement.
      std::array<std::uint64_t, 8> sequences {};  ///< Last accepted feedback sequence for each local controller.
      std::array<bool, 8> active {};  ///< Motors requiring an explicit stop on disconnect.
      std::array<std::chrono::steady_clock::time_point, 8> updated {};  ///< Last router refresh.
    };

    std::map<std::string, feedback_binding_t> feedback_;  ///< Current stream queues, bounded to 64 clients.
    std::map<std::string, std::uint64_t> sent_sequences_;  ///< Latest input watermark sent for each source.
    std::uint64_t sequence_ {};  ///< Monotonic input ordering across pipe reconnects.
    std::thread worker_;  ///< Owns pipe I/O; never the video or input thread.

    /** @brief Stop every active controller on one stream. @param binding Stream binding, mutex held. */
    static void stop_feedback(feedback_binding_t &binding) {
      for (int pad = 0; pad < 8; ++pad) {
        if (binding.active[pad] && binding.sink) {
          binding.sink(pad, 0, 0);
        }
        binding.active[pad] = false;
      }
    }

    /** @brief Stop all motors after a pipe failure or shutdown. */
    void stop_all_feedback() {
      std::lock_guard lock(mutex_);
      for (auto &[device, binding] : feedback_) {
        stop_feedback(binding);
        binding.sequences = {};
        binding.minimum_inputs.fill(sequence_ + 1);
      }
    }

    /** @brief Write snapshots and 100 ms liveness heartbeats over a local-only named pipe. */
    void run() {
#ifdef _WIN32
  #ifdef SUNSHINE_TESTS
      // Unit tests exercise queues directly; only explicit pipe fixtures use I/O.
      if (!_wgetenv(L"PCG_INPUT_PIPE")) {
        return;
      }
  #endif
      HANDLE pipe = INVALID_HANDLE_VALUE;
      auto last_send = std::chrono::steady_clock::time_point {};
      while (!stopping_) {
        expire_feedback(std::chrono::steady_clock::now());
        std::map<std::string, snapshot_t> states;
        {
          std::unique_lock lock(mutex_);
          ready_.wait_for(lock, std::chrono::milliseconds(5), [&] {
            return dirty_ || stopping_;
          });
          if (stopping_) {
            break;
          }
          if (dirty_ || std::chrono::steady_clock::now() - last_send >= std::chrono::milliseconds(100)) {
            states = sources_;
            dirty_ = false;
            last_send = std::chrono::steady_clock::now();
          }
        }
        if (pipe != INVALID_HANDLE_VALUE) {
          DWORD available {};
          bool connected = PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) != 0;
          for (int n = 0; connected && available && n < 128; ++n) {
            std::array<std::uint8_t, 160> bytes {};
            OVERLAPPED operation {};
            operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            DWORD read {};
            bool done = operation.hEvent && ReadFile(pipe, bytes.data(), DWORD(bytes.size()), &read, &operation);
            if (!done && operation.hEvent && GetLastError() == ERROR_IO_PENDING) {
              if (WaitForSingleObject(operation.hEvent, 100) == WAIT_OBJECT_0) {
                done = GetOverlappedResult(pipe, &operation, &read, FALSE);
              } else {
                CancelIoEx(pipe, &operation);
                WaitForSingleObject(operation.hEvent, INFINITE);
              }
            }
            if (operation.hEvent) {
              CloseHandle(operation.hEvent);
            }
            auto command = done && read == bytes.size() ? decode_feedback(bytes) : std::nullopt;
            if (!command) {
              connected = false;
              break;
            }
            feedback(*command);
            connected = PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) != 0;
          }
          if (!connected) {
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
            stop_all_feedback();
          }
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
          pipe = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
          if (pipe == INVALID_HANDLE_VALUE) {
            continue;
          }
          DWORD mode = PIPE_READMODE_MESSAGE;
          if (!SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
            continue;
          }
        }
        for (const auto &[id, state] : states) {
          std::uint64_t sequence;
          {
            std::lock_guard lock(mutex_);
            sequence = sent_sequences_[id] = ++sequence_;
          }
          auto bytes = encode(state, sequence);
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
            stop_all_feedback();
            break;
          }
        }
      }
      if (pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe);
      }
      stop_all_feedback();
#endif
    }
  };

  /** @brief A paired client's sources, multiplexed into the common local writer. */
  class client_t {
  public:
    /** @brief Bind a client to its certificate digest. @param identity Stable SHA256 identity. */
    explicit client_t(std::string identity):
        identity_(std::move(identity)) {}

    /** @brief Bind the current stream mailbox. @param sink Standard feedback queue callback. */
    void set_feedback(broker_t::feedback_sink_t sink) {
      broker_t::instance().bind_feedback(identity_, std::move(sink));
    }

    /** @brief Destroy after the input owner calls reset(), before broker shutdown. */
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

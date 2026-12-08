#include "CapGpsLocationProvider.h"
#include "CapGpsSensorManager.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/ioctl.h>
#include <termios.h>
#include <thread>
#include <chrono>
#include <unistd.h>
#include <vector>

using platform_linux::radio::CapGpsLocationProvider;
using platform_linux::radio::CapGnssState;

namespace {

int replayChunkCapture(const char* path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) return 2;
  CapGpsLocationProvider parser("/dev/null");
  uint64_t now_ms = 1;
  uint64_t replay_bytes = 0;
  for (;;) {
    unsigned char length_bytes[4]{};
    input.read(reinterpret_cast<char*>(length_bytes), sizeof(length_bytes));
    if (input.gcount() == 0) break;
    if (input.gcount() != static_cast<std::streamsize>(sizeof(length_bytes))) return 3;
    const uint32_t length = static_cast<uint32_t>(length_bytes[0]) |
                            (static_cast<uint32_t>(length_bytes[1]) << 8) |
                            (static_cast<uint32_t>(length_bytes[2]) << 16) |
                            (static_cast<uint32_t>(length_bytes[3]) << 24);
    if (length == 0 || length > 4096) return 4;
    std::string chunk(length, '\0');
    if (!input.read(chunk.data(), static_cast<std::streamsize>(length))) return 5;
    parser.consume(chunk.data(), chunk.size(), now_ms++);
    replay_bytes += length;
  }
  const auto state = parser.snapshotAt(now_ms);
  std::printf("Replay: bytes=%llu chunks-preserved complete=%u valid=%u invalid=%u GGA=%u RMC=%u\n",
              static_cast<unsigned long long>(replay_bytes), state.complete_sentences,
              state.checksum_valid_sentences, state.checksum_errors,
              state.gga_sentences, state.rmc_sentences);
  return state.bytes_received == replay_bytes && state.checksum_valid_sentences > 0 ? 0 : 6;
}

int captureLiveUart(unsigned seconds) {
  CapGpsLocationProvider provider;
  provider.setGpsOn(true);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < deadline) {
    provider.loop();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  const auto state = provider.snapshot();
  std::printf("UART: bytes=%llu complete=%u valid=%u invalid=%u GGA=%u RMC=%u overflows=%u available=%u\n",
              static_cast<unsigned long long>(state.bytes_received), state.complete_sentences,
              state.checksum_valid_sentences, state.checksum_errors,
              state.gga_sentences, state.rmc_sentences, state.line_overflows,
              provider.isActive() ? 1U : 0U);
  provider.stop();
  return state.checksum_valid_sentences > 0 ? 0 : 7;
}

bool testConfiguredUartSpeed() {
  const int master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0) return false;
  char* slave_path = ::ptsname(master);
  if (!slave_path) { ::close(master); return false; }
  CapGpsLocationProvider provider(slave_path);
  provider.setGpsOn(true);
  termios settings{};
  const bool configured = provider.isActive() && ::tcgetattr(master, &settings) == 0 &&
#if defined(__B115200)
      ::cfgetispeed(&settings) == __B115200 && ::cfgetospeed(&settings) == __B115200;
#else
      ::cfgetispeed(&settings) == B115200 && ::cfgetospeed(&settings) == B115200;
#endif
  provider.stop();
  ::close(master);
  return configured;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::string(argv[1]) == "--replay-chunks")
    return replayChunkCapture(argv[2]);
  if (argc == 3 && std::string(argv[1]) == "--capture-live-uart") {
    const unsigned seconds = static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10));
    return seconds > 0 && seconds <= 30 ? captureLiveUart(seconds) : 8;
  }

  assert(testConfiguredUartSpeed());

  std::ifstream fixture(MESHCORE_CAP_GNSS_FIXTURE);
  assert(fixture.good());
  std::string fix, no_fix, comment;
  std::getline(fixture, comment);
  assert(std::getline(fixture, fix) && std::getline(fixture, no_fix));
  fix += "\r\n";
  no_fix += "\r\n";
  CapGpsLocationProvider parser("/dev/null");
  // Parsing is meaningful only in the enabled receiver state. The device
  // path is intentionally unavailable here; recorded bytes exercise parsing.
  parser.setGpsOn(true);

  // Recorded NMEA acquires a fix; coordinates are decimal degrees in e6 and
  // altitude is retained for the LocationProvider interface.
  parser.consume(fix.data(), fix.size(), 1000);
  auto state = parser.snapshotAt(1000);
  assert(state.state == CapGnssState::FixValid);
  assert(state.satellites_used == 8);
  assert(state.has_coordinates);
  assert(state.latitude_e6 == 48117300);
  assert(state.longitude_e6 == 11516667);
  assert(state.altitude_mm == 545400);
  assert(state.fix_age_ms == 0);
  assert(state.bytes_received == fix.size());
  assert(state.complete_sentences == 1 && state.checksum_valid_sentences == 1);
  assert(state.gga_sentences == 1 && state.gga_fix_sentences == 1);
  assert(state.rmc_sentences == 0 && state.checksum_errors == 0);
  assert(state.dollar_bytes == 1 && state.newline_bytes == 1);
  assert(state.non_text_bytes == 0 && state.line_overflows == 0);

  // A no-fix sentence reports searching immediately; a retained prior fix
  // becomes stale after the defined age, rather than disappearing silently.
  parser.consume(no_fix.data(), no_fix.size(), 2000);
  state = parser.snapshotAt(2001);
  assert(state.state == CapGnssState::Searching);
  assert(state.satellites_used == 0);
  state = parser.snapshotAt(7001);
  assert(state.state == CapGnssState::FixStale);
  assert(state.has_coordinates && state.fix_age_ms == 6001);

  // Valid data after loss recovers the fix and starts a fresh age interval.
  parser.consume(fix.data(), fix.size(), 8000);
  state = parser.snapshotAt(8500);
  assert(state.state == CapGnssState::FixValid && state.fix_age_ms == 500);

  // A checksum-corrupted record cannot replace the last valid position/time.
  std::string corrupt = fix;
  corrupt[corrupt.size() - 4] = corrupt[corrupt.size() - 4] == '0' ? '1' : '0';
  parser.consume(corrupt.data(), corrupt.size(), 9000);
  state = parser.snapshotAt(9000);
  assert(state.state == CapGnssState::FixValid);
  assert(state.latitude_e6 == 48117300 && state.fix_age_ms == 1000);
  assert(state.complete_sentences == 4 && state.checksum_valid_sentences == 3);
  assert(state.checksum_errors == 1 && state.gga_sentences == 3);
  char diagnostics[160]{};
  parser.formatDiagnostics(diagnostics, sizeof(diagnostics));
  assert(std::string(diagnostics).find("g=3/2") != std::string::npos);
  assert(std::string(diagnostics).find("c=3/1") != std::string::npos);

  // `gps once` opens the Companion-owned UART without changing the saved
  // preference, then releases it after the first valid fix. The last fix is
  // still reportable while off so the GUI can deliver it after polling.
  {
    const int uart_master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    assert(uart_master >= 0 && ::grantpt(uart_master) == 0 && ::unlockpt(uart_master) == 0);
    char* uart_path = ::ptsname(uart_master);
    assert(uart_path != nullptr);
    CapGpsLocationProvider one_shot(uart_path);
    assert(!one_shot.isGpsOn());
    assert(one_shot.startOnce());
    assert(one_shot.isGpsOn() && one_shot.isActive());
    assert(::write(uart_master, fix.data(), fix.size()) == static_cast<ssize_t>(fix.size()));
    one_shot.loop();
    state = one_shot.snapshot();
    assert(!one_shot.isGpsOn() && !one_shot.isActive());
    assert(state.state == CapGnssState::Off && state.has_coordinates && state.has_fix_age);
    assert(state.latitude_e6 == 48117300 && state.longitude_e6 == 11516667);
    assert(state.fix_age_ms < 1000);
    ::close(uart_master);
  }

  // Missing and already-exclusive UARTs are reported without failing manager
  // startup. This code never controls CAP power, SPI, or the radio reset.
  CapGpsLocationProvider missing("/tmp/meshcore-cap-gnss-no-such-tty");
  missing.setGpsOn(true);
  assert(missing.snapshot().state == CapGnssState::Unavailable);
  assert(missing.snapshot().error == "missing");

  const int master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
  assert(master >= 0 && ::grantpt(master) == 0 && ::unlockpt(master) == 0);
  char* slave_path = ::ptsname(master);
  assert(slave_path != nullptr);
  const int holder = ::open(slave_path, O_RDWR | O_NOCTTY | O_CLOEXEC);
  assert(holder >= 0 && ::ioctl(holder, TIOCEXCL) == 0);
  CapGpsLocationProvider busy(slave_path);
  busy.setGpsOn(true);
  assert(busy.snapshot().state == CapGnssState::Unavailable);
  assert(busy.snapshot().error == "busy");
  assert(::ioctl(holder, TIOCNXCL) == 0);
  ::close(holder);
  std::this_thread::sleep_for(std::chrono::milliseconds(CapGpsLocationProvider::kOpenRetryMs + 50));
  busy.loop();
  assert(busy.isActive());
  ::close(master);
  busy.stop();

  platform_linux::radio::CapGpsSensorManager manager("/tmp/meshcore-cap-gnss-no-such-tty");
  assert(manager.begin());
  assert(manager.getLocationProvider()->isActive() == false);
  assert(static_cast<CapGpsLocationProvider*>(manager.getLocationProvider())
             ->snapshot().state == CapGnssState::Off);
  CayenneLPP telemetry(128);
  assert(telemetry.getSize() == 0);
  assert(manager.querySensors(TELEM_PERM_LOCATION, telemetry));
  assert(telemetry.getSize() == 0);
  assert(manager.node_lat == 0.0 && manager.node_lon == 0.0 && manager.node_altitude == 0.0);

  return 0;
}

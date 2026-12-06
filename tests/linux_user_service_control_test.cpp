#include "../platform/linux/app/UserServiceControl.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

using namespace meshcore_linux;

static void wait(UserServiceControl& control) {
  for (int i = 0; i < 300 && control.busy(); ++i) {
    control.poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  control.poll();
  assert(!control.busy());
}

int main() {
  char templ[] = "/tmp/meshcore-service-control-XXXXXX";
  const char* dir = mkdtemp(templ);
  assert(dir);
  const auto state = std::filesystem::path(dir) / "state";
  const auto executable = std::filesystem::path(dir) / "systemctl";
  {
    std::ofstream out(state); out << "inactive\ndisabled\n";
  }
  {
    std::ofstream out(executable);
    out << "#!/bin/sh\n"
        << "[ \"$1\" = --user ] || exit 40\nshift\n"
        << "case \"$1\" in\n"
        << "show) [ \"$5\" = meshcore-companion.service ] || exit 41; cat '" << state.string() << "' ;;\n"
        << "start|stop|enable|disable) [ \"$2\" = meshcore-companion.service ] || exit 42; "
        << "sed -n '1p' '" << state.string() << "' > '" << state.string() << ".tmp'; "
        << "sed -n '2p' '" << state.string() << "' >> '" << state.string() << ".tmp'; "
        << "case \"$1\" in start) sed -i '1s/.*/active/' '" << state.string() << ".tmp' ;; "
        << "stop) sed -i '1s/.*/inactive/' '" << state.string() << ".tmp' ;; "
        << "enable) sed -i '2s/.*/enabled/' '" << state.string() << ".tmp' ;; "
        << "disable) sed -i '2s/.*/disabled/' '" << state.string() << ".tmp' ;; esac; "
        << "mv '" << state.string() << ".tmp' '" << state.string() << "' ;;\n"
        << "*) exit 43 ;;\nesac\n";
  }
  chmod(executable.c_str(), 0755);

  UserServiceControl control(executable.string());
  control.refresh(); wait(control);
  assert(control.state() == UserServiceState::Inactive && !control.autostart());
  std::string error;
  assert(control.request(UserServiceAction::Start, error)); wait(control);
  control.refresh(); wait(control);
  assert(control.state() == UserServiceState::Active);
  assert(control.request(UserServiceAction::Enable, error)); wait(control);
  control.refresh(); wait(control);
  assert(control.autostart());
  assert(control.request(UserServiceAction::Stop, error)); wait(control);
  control.refresh(); wait(control);
  assert(control.state() == UserServiceState::Inactive && control.autostart());
  assert(control.request(UserServiceAction::Disable, error)); wait(control);
  control.refresh(); wait(control);
  assert(!control.autostart());
  { std::ofstream out(state); out << "failed\ndisabled\n"; }
  control.refresh(); wait(control);
  assert(control.state() == UserServiceState::Failed);
  assert(control.request(UserServiceAction::Start, error)); wait(control);
  control.refresh(); wait(control);
  assert(control.state() == UserServiceState::Active && !control.autostart());

  // AppStore installs the system instance unit. The ordinary GUI can query
  // and control only that instance through non-interactive sudo.
  const auto systemctl = std::filesystem::path(dir) / "systemctl-system";
  const auto sudo = std::filesystem::path(dir) / "sudo";
  const auto system_state = std::filesystem::path(dir) / "system-state";
  { std::ofstream out(system_state); out << "inactive\ndisabled\n"; }
  {
    std::ofstream out(systemctl);
    out << "#!/bin/sh\n"
        << "case \"$1\" in\n"
        << "  show) [ \"$6\" = meshcore-companion@$(id -un).service ] || exit 51; "
        << "printf 'loaded\\n'; cat '" << system_state.string() << "' ;;\n"
        << "  start|stop|enable|disable) [ \"$2\" = meshcore-companion@$(id -un).service ] || exit 52; "
        << "sed -n '1p' '" << system_state.string() << "' > '" << system_state.string() << ".tmp'; "
        << "sed -n '2p' '" << system_state.string() << "' >> '" << system_state.string() << ".tmp'; "
        << "case \"$1\" in start) sed -i '1s/.*/active/' '" << system_state.string() << ".tmp' ;; "
        << "stop) sed -i '1s/.*/inactive/' '" << system_state.string() << ".tmp' ;; "
        << "enable) sed -i '2s/.*/enabled/' '" << system_state.string() << ".tmp' ;; "
        << "disable) sed -i '2s/.*/disabled/' '" << system_state.string() << ".tmp' ;; esac; "
        << "mv '" << system_state.string() << ".tmp' '" << system_state.string() << "' ;;\n"
        << "esac\n";
  }
  chmod(systemctl.c_str(), 0755);
  {
    std::ofstream out(sudo);
    out << "#!/bin/sh\n[ \"$1\" = -n ] || exit 61\nshift\nexec \"$@\"\n";
  }
  chmod(sudo.c_str(), 0755);
  UserServiceControl system_service(systemctl.string(), true, sudo.string());
  system_service.refresh(); wait(system_service);
  assert(system_service.state() == UserServiceState::Inactive && !system_service.autostart());
  std::string system_error;
  assert(system_service.request(UserServiceAction::Start, system_error)); wait(system_service);
  system_service.refresh(); wait(system_service);
  assert(system_service.state() == UserServiceState::Active);
  assert(system_service.request(UserServiceAction::Enable, system_error)); wait(system_service);
  system_service.refresh(); wait(system_service);
  assert(system_service.autostart());
  assert(system_service.request(UserServiceAction::Stop, system_error)); wait(system_service);
  system_service.refresh(); wait(system_service);
  assert(system_service.state() == UserServiceState::Inactive && system_service.autostart());
  assert(system_service.request(UserServiceAction::Disable, system_error)); wait(system_service);
  system_service.refresh(); wait(system_service);
  assert(!system_service.autostart());

  std::filesystem::remove_all(dir);
}

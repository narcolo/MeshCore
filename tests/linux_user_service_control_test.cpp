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
  std::filesystem::remove_all(dir);
}

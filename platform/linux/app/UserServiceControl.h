#pragma once

#include <string>

namespace meshcore_linux {

enum class UserServiceState { Unknown, Inactive, Activating, Active, Deactivating, Failed };
enum class UserServiceAction { None, Start, Stop, Enable, Disable };

class UserServiceControl {
 public:
  explicit UserServiceControl(std::string systemctl_path = "/usr/bin/systemctl",
                              bool system_service_mode = false,
                              std::string sudo_path = "/usr/bin/sudo");
  ~UserServiceControl();
  UserServiceControl(const UserServiceControl&) = delete;
  UserServiceControl& operator=(const UserServiceControl&) = delete;

  bool request(UserServiceAction action, std::string& error);
  void poll();
  void refresh();
  UserServiceState state() const { return state_; }
  bool autostart() const { return autostart_; }
  bool busy() const { return child_ > 0; }
  bool operationBusy() const { return child_ > 0 && !child_is_query_; }
  const std::string& message() const { return message_; }

 private:
  bool spawn(const char* operation, bool query, std::string& error);
  void finishChild();
  int child_ = -1;
  int output_fd_ = -1;
  bool child_is_query_ = false;
  bool system_service_mode_ = false;
  std::string output_;
  std::string unit_name_ = "meshcore-companion.service";
  std::string systemctl_path_;
  std::string sudo_path_;
  std::string message_ = "Checking Companion service";
  UserServiceState state_ = UserServiceState::Unknown;
  bool autostart_ = false;
};

} // namespace meshcore_linux

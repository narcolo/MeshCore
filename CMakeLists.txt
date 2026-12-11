cmake_minimum_required(VERSION 3.16)
project(meshcore-native-linux LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

# Build the official Companion core with Linux-specific transport and
# hardware adapters from platform/linux.
option(MESHCORE_NATIVE_LINUX_REAL_RADIO
  "Build the real-SX1262 target (platform/linux/hardware + radio, vendored RadioLib). OFF builds the SimRadio target instead." OFF)

# Enable the Linux BlueZ/GDBus BLE Companion transport.
option(MESHCORE_LINUX_BLE
  "Build with the Linux BlueZ BLE Companion transport (requires gio-unix-2.0 via pkg-config)." OFF)

option(MESHCORE_LINUX_TCP
  "Build the native Linux Companion TCP transport (127.0.0.1:5000 by default)." ON)
option(MESHCORE_LINUX_TCP_TESTS
  "Build the Linux TCP transport socket tests." OFF)
option(MESHCORE_LINUX_MESSAGE_CHIME
  "Build the optional incoming-message chime in the Linux real-radio Companion." ON)

option(MESHCORE_LINUX_LVGL
  "Build the optional 320x170 LVGL Cardputer keyboard app (uses vendored LVGL 9.2.2)." OFF)
set(MESHCORE_APP_LAUNCH_ROOT "/usr/share/APPLaunch" CACHE PATH
  "Cardputer Zero AppLaunch data root for the MeshCore desktop entry and icon.")
file(STRINGS "${CMAKE_SOURCE_DIR}/packaging/cardputer-zero-deb/upstream-version"
  MESHCORE_DEFAULT_UPSTREAM_VERSION LIMIT_COUNT 1)
file(STRINGS "${CMAKE_SOURCE_DIR}/platform/linux/app/gui-version"
  MESHCORE_DEFAULT_GUI_VERSION LIMIT_COUNT 1)
if(NOT MESHCORE_DEFAULT_UPSTREAM_VERSION OR NOT MESHCORE_DEFAULT_GUI_VERSION)
  set(MESHCORE_DEFAULT_APP_VERSION "development")
else()
  set(MESHCORE_DEFAULT_APP_VERSION
    "v${MESHCORE_DEFAULT_UPSTREAM_VERSION}-gui${MESHCORE_DEFAULT_GUI_VERSION}")
endif()
set(MESHCORE_APP_VERSION "${MESHCORE_DEFAULT_APP_VERSION}" CACHE STRING
  "Version embedded in the LVGL GUI; derived from Companion and GUI versions.")
if(NOT MESHCORE_DEFAULT_GUI_VERSION)
  set(MESHCORE_DEFAULT_GUI_VERSION "development")
endif()
set(MESHCORE_GUI_VERSION "${MESHCORE_DEFAULT_GUI_VERSION}" CACHE STRING
  "Independent version of the Cardputer Zero LVGL GUI.")

option(MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE
  "Enable opt-in pipe bridging between separate SimRadio processes for local TCP integration tests." OFF)

set(MC ${CMAKE_SOURCE_DIR})

if(MESHCORE_LINUX_BLE)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GIO_UNIX REQUIRED gio-unix-2.0)
endif()

if(NOT EXISTS ${MC}/src/Mesh.h)
  message(FATAL_ERROR "src/Mesh.h not found -- run this from the meshcore-native-linux checkout root.")
endif()

if(MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE AND (MESHCORE_NATIVE_LINUX_REAL_RADIO OR NOT MESHCORE_LINUX_TCP))
  message(FATAL_ERROR "MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE requires the SimRadio target and MESHCORE_LINUX_TCP=ON.")
endif()

# Sources shared by SimRadio and real-radio targets.
set(MC_CORE_COMMON_SOURCES
  ${MC}/src/Dispatcher.cpp
  ${MC}/src/Identity.cpp
  ${MC}/src/Mesh.cpp
  ${MC}/src/Packet.cpp
  ${MC}/src/Utils.cpp

  ${MC}/src/helpers/AdvertDataHelpers.cpp
  ${MC}/src/helpers/BaseChatMesh.cpp
  ${MC}/src/helpers/ClientACL.cpp
  ${MC}/src/helpers/CommonCLI.cpp
  ${MC}/src/helpers/CommonGpsPrefs.cpp
  ${MC}/src/helpers/CommonRadioPrefs.cpp
  ${MC}/src/helpers/ConfigSerializer.cpp
  ${MC}/src/helpers/DynamicConfigSerializer.cpp
  ${MC}/src/helpers/IdentityStore.cpp
  ${MC}/src/helpers/RegionMap.cpp
  ${MC}/src/helpers/StaticPoolPacketManager.cpp
  ${MC}/src/helpers/TransportKeyStore.cpp
  ${MC}/src/helpers/TxtDataHelpers.cpp
  ${MC}/src/helpers/ui/buzzer.cpp

  ${MC}/lib/ed25519/add_scalar.c
  ${MC}/lib/ed25519/fe.c
  ${MC}/lib/ed25519/ge.c
  ${MC}/lib/ed25519/key_exchange.c
  ${MC}/lib/ed25519/keypair.c
  ${MC}/lib/ed25519/sc.c
  ${MC}/lib/ed25519/seed.c
  ${MC}/lib/ed25519/sha512.c
  ${MC}/lib/ed25519/sign.c
  ${MC}/lib/ed25519/verify.c

  # Arduino-compatible crypto and sensor payload dependencies. See their
  # source headers and platform/linux/thirdparty/NOTICE.md for notices.
  ${MC}/platform/linux/thirdparty/crypto/AES128.cpp
  ${MC}/platform/linux/thirdparty/crypto/AESCommon.cpp
  ${MC}/platform/linux/thirdparty/crypto/BigNumberUtil.cpp
  ${MC}/platform/linux/thirdparty/crypto/BlockCipher.cpp
  ${MC}/platform/linux/thirdparty/crypto/Crypto.cpp
  ${MC}/platform/linux/thirdparty/crypto/Curve25519.cpp
  ${MC}/platform/linux/thirdparty/crypto/Ed25519.cpp
  ${MC}/platform/linux/thirdparty/crypto/Hash.cpp
  ${MC}/platform/linux/thirdparty/crypto/rng_stub.cpp
  ${MC}/platform/linux/thirdparty/crypto/SHA256.cpp
  ${MC}/platform/linux/thirdparty/crypto/SHA512.cpp
  ${MC}/platform/linux/thirdparty/cayennelpp/CayenneLPP.cpp
  ${MC}/platform/linux/thirdparty/cayennelpp/CayenneLPPPolyline.cpp

  ${MC}/examples/companion_radio/MyMesh.cpp
  ${MC}/examples/companion_radio/DataStore.cpp
)

set(MC_CORE_COMMON_INCLUDES
  ${MC}/platform/linux/arduino_shim
  ${MC}/platform/linux/thirdparty/crypto
  ${MC}/platform/linux/thirdparty/cayennelpp
  ${MC}/platform/linux/thirdparty/arduinojson
  ${MC}/lib/ed25519
  ${MC}/src
  ${MC}/examples/companion_radio
)

set(MC_CORE_COMMON_DEFINES
  SIM_PLATFORM
  MESHCORE_LINUX_DYNAMIC_CONTACTS=1
  MESH_DEBUG=0
  MAX_GROUP_CHANNELS=8
  ENV_INCLUDE_GPS=1
  UI_SENSORS_PAGE=1
)

# Keep byte handling consistent between host and ARM builds.
set(MC_CORE_COMMON_OPTIONS -funsigned-char)

# This dependency uses fixed-width integer types from Arduino's transitive
# includes; add the standard integer header for the native CMake build.
set_source_files_properties(
  ${MC}/platform/linux/thirdparty/cayennelpp/CayenneLPPPolyline.cpp
  PROPERTIES COMPILE_OPTIONS "-include;cstdint"
)

if(NOT MESHCORE_NATIVE_LINUX_REAL_RADIO)
  # ---------------------------------------------------------------------------
  # Default target: SimRadio in place of real hardware. Confirms the
  # official, unmodified companion_radio sources compile and link at all
  # on native Linux before attempting the real-hardware path.
  # ---------------------------------------------------------------------------
  add_library(mc_core STATIC
    ${MC_CORE_COMMON_SOURCES}
    ${MC}/platform/linux/sim_reused/target.cpp
    # Supplies the default platform callback implementation required by the
    # native simulation target.
    ${MC}/platform/linux/sim_reused/LocationProviderKeyFunction.cpp
  )
  if(MESHCORE_LINUX_BLE)
    target_sources(mc_core PRIVATE ${MC}/platform/linux/transport/LinuxBleSerialInterface.cpp)
    target_include_directories(mc_core PRIVATE ${GIO_UNIX_INCLUDE_DIRS})
    target_compile_options(mc_core PRIVATE ${GIO_UNIX_CFLAGS_OTHER})
  endif()
  if(MESHCORE_LINUX_TCP)
    target_sources(mc_core PRIVATE ${MC}/platform/linux/transport/LinuxTcpSerialInterface.cpp)
  endif()
  target_include_directories(mc_core PUBLIC
    ${MC}/platform/linux/sim_reused
    ${MC_CORE_COMMON_INCLUDES}
  )
  target_compile_definitions(mc_core PUBLIC ${MC_CORE_COMMON_DEFINES})
  target_compile_options(mc_core PRIVATE ${MC_CORE_COMMON_OPTIONS}
    # Real board builds get Arduino.h force-included by PlatformIO's
    # Arduino framework builder for every translation unit; FILESYSTEM's
    # own SIM_PLATFORM definition (see Arduino.h shim's own comment) is
    # added there specifically because official IdentityStore.h/etc. have
    # no SIM_PLATFORM branch of their own to rely on instead.
    $<$<COMPILE_LANGUAGE:CXX>:-include;${MC}/platform/linux/arduino_shim/Arduino.h>
  )

  add_executable(meshcore-native-linux-companion
    ${MC}/examples/companion_radio/main.cpp
    ${MC}/platform/linux/sim_reused/sim_main.cpp
  )
  target_link_libraries(meshcore-native-linux-companion PRIVATE mc_core)
  target_compile_definitions(meshcore-native-linux-companion PRIVATE MESHCORE_REAL_RADIO=0)
  if(MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE)
    target_compile_definitions(meshcore-native-linux-companion PRIVATE MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE)
  endif()
  if(MESHCORE_LINUX_BLE)
    # BLE_PIN_CODE=123456: the exact same stock default value real
    # boards' own platformio.ini envs define (main.cpp:204's own
    # comment) -- used only as a fallback while NodePrefs.ble_pin is
    # still its own default (0), never a Linux-specific deviation.
    target_compile_definitions(meshcore-native-linux-companion PRIVATE BLE_PIN_CODE=123456)
    target_include_directories(meshcore-native-linux-companion PRIVATE ${GIO_UNIX_INCLUDE_DIRS})
    target_link_libraries(meshcore-native-linux-companion PRIVATE ${GIO_UNIX_LIBRARIES})
    target_link_directories(meshcore-native-linux-companion PRIVATE ${GIO_UNIX_LIBRARY_DIRS})
  endif()
  if(MESHCORE_LINUX_TCP)
    target_compile_definitions(meshcore-native-linux-companion PRIVATE MESHCORE_LINUX_TCP)
    add_executable(meshcore-linux-app
      ${MC}/platform/linux/app/CompanionTools.cpp
      ${MC}/platform/linux/app/meshcore_linux_app.cpp)
    target_include_directories(meshcore-linux-app PRIVATE ${MC}/platform/linux/app)
  endif()

else()
  # Real SX1262 target with the Linux hardware adapters and vendored
  # RadioLib implementation.
  if(NOT EXISTS ${MC}/third_party/RadioLib/src/RadioLib.h)
    message(FATAL_ERROR "third_party/RadioLib is missing -- see third_party/RadioLib/NOTICE.md.")
  endif()
  file(GLOB_RECURSE RADIOLIB_SOURCES ${MC}/third_party/RadioLib/src/*.cpp)

  add_library(mc_core_real_radio STATIC
    ${MC_CORE_COMMON_SOURCES}
    ${MC}/src/helpers/radiolib/RadioLibWrappers.cpp
    ${MC}/platform/linux/hardware/LinuxSpi.cpp
    ${MC}/platform/linux/hardware/LinuxGpio.cpp
    ${MC}/platform/linux/hardware/LinuxI2c.cpp
    ${MC}/platform/linux/hardware/Pi4ioExpander.cpp
    ${MC}/platform/linux/hardware/HatPower.cpp
    ${RADIOLIB_SOURCES}
    ${MC}/platform/linux/radio/LinuxRadioLibHal.cpp
    ${MC}/platform/linux/radio/LinuxSX1262Init.cpp
    ${MC}/platform/linux/radio/CapGpsLocationProvider.cpp
    ${MC}/platform/linux/radio/CapGpsSensorManager.cpp
    ${MC}/platform/linux/radio/target.cpp
    ${MC}/platform/linux/sim_reused/LocationProviderKeyFunction.cpp
  )
  if(MESHCORE_LINUX_BLE)
    target_sources(mc_core_real_radio PRIVATE ${MC}/platform/linux/transport/LinuxBleSerialInterface.cpp)
    target_include_directories(mc_core_real_radio PRIVATE ${GIO_UNIX_INCLUDE_DIRS})
    target_compile_options(mc_core_real_radio PRIVATE ${GIO_UNIX_CFLAGS_OTHER})
  endif()
  if(MESHCORE_LINUX_TCP)
    target_sources(mc_core_real_radio PRIVATE ${MC}/platform/linux/transport/LinuxTcpSerialInterface.cpp)
  endif()
  target_include_directories(mc_core_real_radio PUBLIC
    # platform/linux/radio FIRST so `#include <target.h>` (MyMesh.h) picks
    # this project's real target.h, not platform/linux/sim_reused/target.h
    # -- both stay on the path since target.h itself still reuses a few
    # Sim*.h files by bare filename (board/RTC/sensors; see that file).
    ${MC}/platform/linux/radio
    ${MC}/platform/linux/sim_reused
    ${MC_CORE_COMMON_INCLUDES}
    ${MC}/src/helpers/radiolib
    ${MC}/platform/linux/hardware
    ${MC}/third_party/RadioLib/src
  )
  target_compile_definitions(mc_core_real_radio PUBLIC ${MC_CORE_COMMON_DEFINES}
    RADIOLIB_GODMODE=1
    RADIOLIB_STATIC_ONLY=1
    LORA_FREQ=869.618
    LORA_BW=62.5
    LORA_SF=8
    LORA_TX_POWER=22
  )
  target_compile_options(mc_core_real_radio PUBLIC
    ${MC_CORE_COMMON_OPTIONS}
    -Wno-deprecated-declarations
    $<$<COMPILE_LANGUAGE:CXX>:-include;${MC}/platform/linux/arduino_shim/Arduino.h>
  )
  set_source_files_properties(
    ${MC}/platform/linux/thirdparty/cayennelpp/CayenneLPPPolyline.cpp
    TARGET_DIRECTORY mc_core_real_radio
    PROPERTIES COMPILE_OPTIONS "-include;cstdint"
  )

  add_executable(meshcore-native-linux-companion-real-radio
    ${MC}/examples/companion_radio/main.cpp
    ${MC}/platform/linux/sim_reused/sim_main.cpp
    ${MC}/platform/linux/runtime/LinuxProcessLock.cpp
  )
  target_link_libraries(meshcore-native-linux-companion-real-radio PRIVATE mc_core_real_radio)
  target_compile_definitions(meshcore-native-linux-companion-real-radio PRIVATE MESHCORE_REAL_RADIO=1)
  if(MESHCORE_LINUX_MESSAGE_CHIME)
    find_package(Threads REQUIRED)
    target_sources(meshcore-native-linux-companion-real-radio PRIVATE
      ${MC}/platform/linux/audio/ChisperC7.cpp
      ${MC}/platform/linux/audio/LinuxIncomingMessageChime.cpp)
    target_include_directories(meshcore-native-linux-companion-real-radio PRIVATE
      ${MC}/platform/linux/audio ${MC}/examples/companion_radio)
    target_compile_definitions(meshcore-native-linux-companion-real-radio PRIVATE
      MESHCORE_LINUX_MESSAGE_CHIME)
    target_link_libraries(meshcore-native-linux-companion-real-radio PRIVATE Threads::Threads)
  endif()
  if(MESHCORE_LINUX_BLE)
    target_compile_definitions(meshcore-native-linux-companion-real-radio PRIVATE BLE_PIN_CODE=123456)
    target_include_directories(meshcore-native-linux-companion-real-radio PRIVATE ${GIO_UNIX_INCLUDE_DIRS})
    target_link_libraries(meshcore-native-linux-companion-real-radio PRIVATE ${GIO_UNIX_LIBRARIES})
    target_link_directories(meshcore-native-linux-companion-real-radio PRIVATE ${GIO_UNIX_LIBRARY_DIRS})
  endif()
  if(MESHCORE_LINUX_TCP)
    target_compile_definitions(meshcore-native-linux-companion-real-radio PRIVATE MESHCORE_LINUX_TCP)
    add_executable(meshcore-linux-app
      ${MC}/platform/linux/app/CompanionTools.cpp
      ${MC}/platform/linux/app/meshcore_linux_app.cpp)
    target_include_directories(meshcore-linux-app PRIVATE ${MC}/platform/linux/app)
  endif()
endif()

if(MESHCORE_LINUX_LVGL)
  include(GNUInstallDirs)
  if(NOT MESHCORE_LINUX_TCP)
    message(FATAL_ERROR "MESHCORE_LINUX_LVGL requires MESHCORE_LINUX_TCP=ON.")
  endif()
  if(NOT EXISTS ${MC}/third_party/lvgl/lvgl.h)
    message(FATAL_ERROR "third_party/lvgl is required; see third_party/lvgl/LICENCE.txt.")
  endif()
  file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS ${MC}/third_party/lvgl/src/*.c)
  # New locale dictionary translation units are picked up automatically; each
  # UI target shares the same registered dictionary set.
  file(GLOB MESHCORE_UI_DICTIONARIES CONFIGURE_DEPENDS
    ${MC}/platform/linux/app/UiStrings*.cpp)
  list(FILTER LVGL_SOURCES EXCLUDE REGEX "/drivers/")
  list(FILTER LVGL_SOURCES EXCLUDE REGEX "/libs/")
  list(FILTER LVGL_SOURCES EXCLUDE REGEX "/others/")
  list(APPEND LVGL_SOURCES
    ${MC}/third_party/lvgl/src/drivers/display/fb/lv_linux_fbdev.c
    ${MC}/third_party/lvgl/src/libs/bin_decoder/lv_bin_decoder.c)
  add_library(meshcore_lvgl STATIC ${LVGL_SOURCES})
  target_include_directories(meshcore_lvgl PUBLIC
    ${MC}/third_party/lvgl
    ${MC}/platform/linux/app)
  target_compile_definitions(meshcore_lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
  target_link_libraries(meshcore_lvgl PUBLIC m)

  add_executable(meshcore-linux-lvgl-app
    ${MC}/platform/linux/app/AppVersion.cpp
    ${MC}/platform/linux/app/CompanionTools.cpp
    ${MC}/platform/linux/app/ChannelHistoryStore.cpp
    ${MC}/platform/linux/app/DirectMessageHistoryStore.cpp
    ${MC}/platform/linux/app/RepeaterLoginStore.cpp
    ${MC}/platform/linux/app/DisplaySleepControl.cpp
    ${MC}/platform/linux/app/KeyboardLayoutStore.cpp
    ${MC}/platform/linux/app/LanguageStore.cpp
    ${MC}/platform/linux/app/UiTheme.cpp
    ${MC}/platform/linux/app/ThemeStore.cpp
    ${MC}/platform/linux/app/UiLocalization.cpp
    ${MC}/platform/linux/app/CompactStatusHeader.cpp
    ${MESHCORE_UI_DICTIONARIES}
    ${MC}/platform/linux/app/EmojiDisplayText.cpp
    ${MC}/platform/linux/thirdparty/crypto/Crypto.cpp
    ${MC}/platform/linux/thirdparty/crypto/Hash.cpp
    ${MC}/platform/linux/thirdparty/crypto/SHA256.cpp
    ${MC}/platform/linux/app/UserServiceControl.cpp
    ${MC}/platform/linux/app/CompanionUi.cpp
    ${MC}/platform/linux/app/meshcore_linux_lvgl_app.cpp)
  target_include_directories(meshcore-linux-lvgl-app PRIVATE
    ${MC}/platform/linux/app
    ${MC}/third_party/lvgl
    ${MC}/platform/linux/thirdparty/crypto)
  target_link_libraries(meshcore-linux-lvgl-app PRIVATE meshcore_lvgl)
  target_compile_definitions(meshcore-linux-lvgl-app PRIVATE
    MESHCORE_APP_VERSION=\"${MESHCORE_APP_VERSION}\"
    MESHCORE_GUI_VERSION=\"${MESHCORE_GUI_VERSION}\")
  install(TARGETS meshcore-linux-lvgl-app RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${MC}/platform/linux/app/meshcore.desktop
    DESTINATION ${MESHCORE_APP_LAUNCH_ROOT}/applications)
  install(FILES ${MC}/platform/linux/app/meshcore-native-linux.png
    DESTINATION ${MESHCORE_APP_LAUNCH_ROOT}/share/images)
endif()

if(MESHCORE_LINUX_TCP_TESTS)
  enable_testing()
  add_test(NAME cardputer-zero-release-profiles
    COMMAND bash ${MC}/tests/test_cardputer_zero_release_profiles.sh)
  add_test(NAME cardputer-zero-versioning
    COMMAND bash ${MC}/tests/test_cardputer_zero_versioning.sh)
  add_executable(linux-tcp-transport-test
    ${MC}/tests/linux_tcp_serial_interface_test.cpp
    ${MC}/platform/linux/transport/LinuxTcpSerialInterface.cpp)
  target_include_directories(linux-tcp-transport-test PRIVATE
    ${MC}/platform/linux/arduino_shim ${MC}/src)
  target_compile_options(linux-tcp-transport-test PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-include;${MC}/platform/linux/arduino_shim/Arduino.h>)
  add_test(NAME linux-tcp-transport COMMAND linux-tcp-transport-test)
  add_executable(linux-companion-tools-test
    ${MC}/tests/linux_companion_tools_test.cpp
    ${MC}/platform/linux/app/CompanionTools.cpp)
  target_include_directories(linux-companion-tools-test PRIVATE ${MC}/platform/linux/app)
  add_test(NAME linux-companion-tools COMMAND linux-companion-tools-test)
  add_executable(linux-cap-gnss-test
    ${MC}/tests/linux_cap_gnss_test.cpp
    ${MC}/platform/linux/radio/CapGpsLocationProvider.cpp
    ${MC}/platform/linux/radio/CapGpsSensorManager.cpp
    ${MC}/platform/linux/thirdparty/cayennelpp/CayenneLPP.cpp
    ${MC}/platform/linux/thirdparty/cayennelpp/CayenneLPPPolyline.cpp
    ${MC}/platform/linux/sim_reused/LocationProviderKeyFunction.cpp)
  target_include_directories(linux-cap-gnss-test PRIVATE
    ${MC}/platform/linux/radio
    ${MC}/platform/linux/arduino_shim
    ${MC}/platform/linux/thirdparty/cayennelpp
    ${MC}/platform/linux/thirdparty/crypto
    ${MC}/platform/linux/thirdparty/arduinojson
    ${MC}/lib/ed25519
    ${MC}/src
    ${MC}/examples/companion_radio)
  target_compile_options(linux-cap-gnss-test PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-include;${MC}/platform/linux/arduino_shim/Arduino.h>)
  target_compile_definitions(linux-cap-gnss-test PRIVATE
    MESHCORE_CAP_GNSS_FIXTURE="${MC}/tests/fixtures/cap_gnss_nmea.txt")
  add_test(NAME linux-cap-gnss COMMAND linux-cap-gnss-test)
  add_executable(linux-notification-chime-test
    ${MC}/tests/linux_notification_chime_test.cpp
    ${MC}/platform/linux/audio/ChisperC7.cpp)
  target_include_directories(linux-notification-chime-test PRIVATE ${MC})
  add_test(NAME linux-notification-chime COMMAND linux-notification-chime-test)
  add_executable(linux-notification-chime-preview
    ${MC}/tools/linux/notification_chime_preview.cpp
    ${MC}/platform/linux/audio/ChisperC7.cpp)
  target_include_directories(linux-notification-chime-preview PRIVATE ${MC})
  if(NOT MESHCORE_NATIVE_LINUX_REAL_RADIO)
    add_executable(linux-contact-capacity-test
      ${MC}/tests/linux_contact_capacity_test.cpp)
    target_include_directories(linux-contact-capacity-test PRIVATE
      ${MC}/platform/linux/arduino_shim
      ${MC}/platform/linux/sim_reused
      ${MC}/examples/companion_radio
      ${MC}/src)
    target_compile_options(linux-contact-capacity-test PRIVATE
      -funsigned-char
      $<$<COMPILE_LANGUAGE:CXX>:-include;${MC}/platform/linux/arduino_shim/Arduino.h>)
    target_link_libraries(linux-contact-capacity-test PRIVATE mc_core)
    add_test(NAME linux-contact-capacity COMMAND linux-contact-capacity-test)
    add_executable(linux-companion-message-queue-test
      ${MC}/tests/linux_companion_message_queue_test.cpp)
    target_include_directories(linux-companion-message-queue-test PRIVATE
      ${MC}/platform/linux/arduino_shim
      ${MC}/platform/linux/sim_reused
      ${MC}/examples/companion_radio
      ${MC}/src)
    target_compile_options(linux-companion-message-queue-test PRIVATE
      -funsigned-char
      $<$<COMPILE_LANGUAGE:CXX>:-include;${MC}/platform/linux/arduino_shim/Arduino.h>)
    target_link_libraries(linux-companion-message-queue-test PRIVATE mc_core)
    add_test(NAME linux-companion-message-queue COMMAND linux-companion-message-queue-test)
    add_executable(linux-companion-advert-location-test
      ${MC}/tests/linux_companion_advert_location_test.cpp)
    target_include_directories(linux-companion-advert-location-test PRIVATE
      ${MC}/platform/linux/arduino_shim
      ${MC}/platform/linux/sim_reused
      ${MC}/examples/companion_radio
      ${MC}/src)
    target_compile_options(linux-companion-advert-location-test PRIVATE
      -funsigned-char
      $<$<COMPILE_LANGUAGE:CXX>:-include;${MC}/platform/linux/arduino_shim/Arduino.h>)
    target_link_libraries(linux-companion-advert-location-test PRIVATE mc_core)
    add_test(NAME linux-companion-advert-location COMMAND linux-companion-advert-location-test)
  endif()
  add_executable(linux-repeater-login-store-test
    ${MC}/tests/linux_repeater_login_store_test.cpp
    ${MC}/platform/linux/app/RepeaterLoginStore.cpp)
  add_test(NAME linux-repeater-login-store COMMAND linux-repeater-login-store-test)
  add_executable(linux-process-lock-test
    ${MC}/tests/linux_process_lock_test.cpp
    ${MC}/platform/linux/runtime/LinuxProcessLock.cpp)
  add_test(NAME linux-process-lock COMMAND linux-process-lock-test)
  add_executable(linux-keyboard-layout-store-test
    ${MC}/tests/linux_keyboard_layout_store_test.cpp
    ${MC}/platform/linux/app/KeyboardLayoutStore.cpp)
  add_test(NAME linux-keyboard-layout-store COMMAND linux-keyboard-layout-store-test)
  add_executable(linux-channel-history-store-process-test
    ${MC}/tests/linux_channel_history_store_process_test.cpp
    ${MC}/platform/linux/app/ChannelHistoryStore.cpp
    ${MC}/platform/linux/app/DirectMessageHistoryStore.cpp
    ${MC}/platform/linux/thirdparty/crypto/Crypto.cpp
    ${MC}/platform/linux/thirdparty/crypto/Hash.cpp
    ${MC}/platform/linux/thirdparty/crypto/SHA256.cpp)
  target_include_directories(linux-channel-history-store-process-test PRIVATE
    ${MC}/platform/linux/thirdparty/crypto)
  add_test(NAME linux-channel-history-store-process COMMAND linux-channel-history-store-process-test)
  if(MESHCORE_LINUX_LVGL)
    add_executable(linux-lvgl-ui-test
      ${MC}/tests/linux_lvgl_ui_test.cpp
      ${MC}/platform/linux/app/AppVersion.cpp
      ${MC}/platform/linux/app/CompanionTools.cpp
      ${MC}/platform/linux/app/ChannelHistoryStore.cpp
      ${MC}/platform/linux/app/DirectMessageHistoryStore.cpp
      ${MC}/platform/linux/app/RepeaterLoginStore.cpp
      ${MC}/platform/linux/app/DisplaySleepControl.cpp
      ${MC}/platform/linux/app/KeyboardLayoutStore.cpp
      ${MC}/platform/linux/app/LanguageStore.cpp
      ${MC}/platform/linux/app/UiTheme.cpp
      ${MC}/platform/linux/app/ThemeStore.cpp
      ${MC}/platform/linux/app/UiLocalization.cpp
      ${MC}/platform/linux/app/CompactStatusHeader.cpp
      ${MESHCORE_UI_DICTIONARIES}
      ${MC}/platform/linux/app/EmojiDisplayText.cpp
      ${MC}/platform/linux/thirdparty/crypto/Crypto.cpp
      ${MC}/platform/linux/thirdparty/crypto/Hash.cpp
      ${MC}/platform/linux/thirdparty/crypto/SHA256.cpp
      ${MC}/platform/linux/app/CompanionUi.cpp)
    target_compile_definitions(linux-lvgl-ui-test PRIVATE
      MESHCORE_APP_VERSION=\"${MESHCORE_APP_VERSION}\"
      MESHCORE_GUI_VERSION=\"${MESHCORE_GUI_VERSION}\")
    target_include_directories(linux-lvgl-ui-test PRIVATE
      ${MC}/platform/linux/app
      ${MC}/third_party/lvgl
      ${MC}/platform/linux/thirdparty/crypto)
    target_link_libraries(linux-lvgl-ui-test PRIVATE meshcore_lvgl)
    add_test(NAME linux-lvgl-ui COMMAND linux-lvgl-ui-test ${CMAKE_CURRENT_BINARY_DIR}/lvgl-screenshots)
    add_executable(linux-user-service-control-test
      ${MC}/tests/linux_user_service_control_test.cpp
      ${MC}/platform/linux/app/UserServiceControl.cpp)
    add_test(NAME linux-user-service-control COMMAND linux-user-service-control-test)
    if(MESHCORE_LINUX_SIM_RADIO_FD_BRIDGE AND NOT MESHCORE_NATIVE_LINUX_REAL_RADIO)
      add_executable(linux-lvgl-tcp-live-test
        ${MC}/tests/linux_lvgl_tcp_live_test.cpp
        ${MC}/platform/linux/app/AppVersion.cpp
        ${MC}/platform/linux/app/CompanionTools.cpp
        ${MC}/platform/linux/app/ChannelHistoryStore.cpp
        ${MC}/platform/linux/app/DirectMessageHistoryStore.cpp
        ${MC}/platform/linux/app/RepeaterLoginStore.cpp
        ${MC}/platform/linux/app/DisplaySleepControl.cpp
        ${MC}/platform/linux/app/KeyboardLayoutStore.cpp
        ${MC}/platform/linux/app/LanguageStore.cpp
        ${MC}/platform/linux/app/UiTheme.cpp
        ${MC}/platform/linux/app/ThemeStore.cpp
        ${MC}/platform/linux/app/UiLocalization.cpp
        ${MC}/platform/linux/app/CompactStatusHeader.cpp
        ${MESHCORE_UI_DICTIONARIES}
        ${MC}/platform/linux/app/EmojiDisplayText.cpp
        ${MC}/platform/linux/thirdparty/crypto/Crypto.cpp
        ${MC}/platform/linux/thirdparty/crypto/Hash.cpp
        ${MC}/platform/linux/thirdparty/crypto/SHA256.cpp
        ${MC}/platform/linux/app/CompanionUi.cpp)
      target_include_directories(linux-lvgl-tcp-live-test PRIVATE
        ${MC}/platform/linux/app
        ${MC}/third_party/lvgl
        ${MC}/platform/linux/thirdparty/crypto)
      target_link_libraries(linux-lvgl-tcp-live-test PRIVATE meshcore_lvgl)
      add_test(NAME linux-lvgl-tcp-live
        COMMAND linux-lvgl-tcp-live-test $<TARGET_FILE:meshcore-native-linux-companion>)
    endif()
  endif()
endif()

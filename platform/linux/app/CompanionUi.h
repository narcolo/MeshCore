#pragma once

#include "CompanionTools.h"
#include "AppVersion.h"
#include "ChannelHistoryStore.h"
#include "ChannelMentions.h"
#include "CompactStatusHeader.h"
#include "DisplaySleepControl.h"
#include "DirectMessageHistoryStore.h"
#include "KeyboardLayoutStore.h"
#include "LanguageStore.h"
#include "ThemeStore.h"
#include "RepeaterLoginStore.h"
#include <lvgl.h>

#include <deque>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace meshcore_linux {

enum class UiScreen { Channels, ChannelManagement, Contacts, Tools, RepeaterDiscovery, ContactActions, ContactRoute, RepeaterLogin,
                      RepeaterPassword, LoginTimeoutActions, ResetPathConfirm,
                      RepeaterStatus, RepeaterNeighbours, GnssStatus, SharePositionDestinations,
                      SharePositionConfirm, SharePositionWaiting, SharePositionResult,
                      AdvertLocationChoice, AdvertLocationWaiting, AdvertLocationFallback,
                      Conversation, Service, CompanionMenu, GpsMenu,
                      RadioSetupMenu, RadioProfileOptions,
                      RadioSetupName, RadioSetupProfiles,
                      RadioSetupPathHash, RadioSetupScope, RadioSetupManualScope,
                      RadioSetupDiscoveryConfirm, RadioSetupDiscoveryResults,
                      RadioSetupReview, RadioSetupResult, RadioProfileEditor,
                      RadioProfileConfirm, RadioProfileResult, KeyboardSettings,
                      LanguageSettings, ThemeSettings, About };
enum class UiKey { Up, Down, Left, Right, Enter, Send, Back, Backspace, Delete, Tab, PageUp, PageDown, Home, End, Actions, Service, Refresh };
enum class ServiceAction { None, Start, Stop, Enable, Disable };
enum class RepeaterDiscoveryState { Idle, Scanning, Results, NoReplies, CommandError };
enum class ChannelManagementState { AddTypeChoice, NameEntry, PrivateKeyChoice,
                                   SharedKeyEntry, GeneratedKey, RemoveConfirm, Notice };

struct UiMessage {
  std::string text;
  std::string state;
  std::string sender;
  bool outgoing = false;
  uint32_t timestamp = 0;
  uint8_t path_len = 0xff;
  uint32_t received_timestamp = 0;
  uint64_t diagnostic_id = 0;
};

struct SharePositionDestination {
  bool channel = false;
  uint8_t channel_index = 0;
  std::string public_key;
  std::string name;
};

// Render the built-in Public channel without a hashtag and preserve all other
// channel/contact names as stored.
std::string sharePositionDestinationLabel(const SharePositionDestination& destination);

struct RadioScopeChoice {
  std::string name;
  std::vector<uint8_t> key;
  std::vector<std::string> repeaters;
};

struct RadioScopeTarget {
  std::vector<uint8_t> public_key;
  std::string name;
};

class CompanionUi {
 public:
  CompanionUi(CompanionTools& companion, std::vector<Channel> channels,
              std::string state_directory = {},
              std::vector<uint8_t> companion_public_key = {});
  ~CompanionUi();
  CompanionUi(const CompanionUi&) = delete;
  CompanionUi& operator=(const CompanionUi&) = delete;

  void key(UiKey key);
  void text(uint32_t codepoint);
  void pollCompanion(int timeout_ms = 1);
  // Pull all messages already queued by Companion after startup or reconnect;
  // this does not depend on a PUSH_CODE_MSG_WAITING event.
  void syncQueuedMessages();
  void setConnectionError(const std::string& error);
  void setChannels(std::vector<Channel> channels);
  void setChannelSlotCount(uint8_t count) { channel_slot_count_ = count; }
  void setContacts(std::vector<Contact> contacts);
  bool setCompanionPublicKey(const std::vector<uint8_t>& public_key);
  void setLocalNodeName(std::string node_name);
  void setStatus(const std::string& status);
  void updateStatusHeader(bool companion_ready);
  void setStatusHeaderForTest(const CompactStatusSnapshot& snapshot);
  void expireRepeaterDiscoveryForTest();
  bool statusHeaderReadyForTest() const {
    return status_header_ && status_header_->companionReady();
  }
  bool serviceSelectionVisibleForTest() const {
    if (screen_ != UiScreen::Service || !content_) return false;
    const int row_y = 1 + static_cast<int>(service_selection_) * 26 -
        static_cast<int>(lv_obj_get_scroll_y(content_));
    return row_y >= 0 && row_y + 25 <= lv_obj_get_height(content_);
  }
  size_t toolsSelectionForTest() const { return tools_selection_; }
  size_t shareDestinationCountForTest() const { return share_destinations_.size(); }
  size_t shareDestinationSelectionForTest() const { return share_destination_selection_; }
  size_t shareConfirmSelectionForTest() const { return share_confirm_selection_; }
  bool shareActiveForTest() const { return share_active_; }
  bool shareTemporaryGpsForTest() const { return share_temporary_gps_; }
  const std::string& shareResultForTest() const { return share_result_key_; }
  void expireShareWaitForTest() {
    share_deadline_ = std::chrono::steady_clock::now();
    pollCompanion(0);
  }
  void pollShareNowForTest() {
    share_next_poll_ = std::chrono::steady_clock::now();
    pollCompanion(0);
  }
  size_t advertLocationSelectionForTest() const { return advert_location_selection_; }
  size_t advertFallbackSelectionForTest() const { return advert_fallback_selection_; }
  bool advertLocationActiveForTest() const { return advert_location_active_; }
  bool advertTemporaryGpsForTest() const { return advert_temporary_gps_; }
  void expireAdvertLocationForTest() {
    advert_location_deadline_ = std::chrono::steady_clock::now();
    pollCompanion(0);
  }
  void pollAdvertLocationNowForTest() {
    advert_next_poll_ = std::chrono::steady_clock::now();
    pollCompanion(0);
  }
  const std::optional<GnssStatus>& gnssStatusForTest() const { return gnss_status_; }
  const std::string& toolsResultForTest() const { return tools_result_key_; }
  void setIncomingMessageActivityCallback(std::function<void(const char*)> callback) {
    incoming_message_activity_ = std::move(callback);
  }
  bool composerFocused() const { return composer_focused_; }
  const std::string& loginStatus() const { return login_status_; }
  bool textEntryFocused() const { return (screen_ == UiScreen::Conversation && composer_focused_) ||
      (screen_ == UiScreen::RepeaterPassword && !login_custom_remember_focus_) ||
      (screen_ == UiScreen::RadioProfileEditor && radio_profile_field_editing_) ||
      (screen_ == UiScreen::ChannelManagement &&
       (channel_management_state_ == ChannelManagementState::NameEntry ||
        channel_management_state_ == ChannelManagementState::SharedKeyEntry)) ||
      screen_ == UiScreen::RadioSetupName || screen_ == UiScreen::RadioSetupManualScope; }
  KeyboardLayout keyboardLayout() const { return keyboard_layout_; }
  UiLanguage language() const { return language_; }
  size_t languageSelection() const { return language_selection_; }
  UiTheme theme() const { return theme_; }
  size_t themeSelection() const { return theme_selection_; }
  size_t serviceSelectionForTest() const { return service_selection_; }
  size_t companionMenuSelectionForTest() const { return companion_menu_selection_; }
  size_t gpsMenuSelectionForTest() const { return gps_menu_selection_; }
  size_t radioSetupMenuSelectionForTest() const { return radio_setup_menu_selection_; }
  void setAppVersionForTest(std::string version) { app_version_ = std::move(version); }
  const std::string& appVersion() const { return app_version_; }
  const std::string& languageStatus() const { return language_status_; }
  size_t keyboardLayoutSelection() const { return keyboard_layout_selection_; }
  const std::string& keyboardLayoutStatus() const { return keyboard_layout_status_; }
  UiScreen screen() const { return screen_; }
  uint64_t renderGeneration() const { return render_generation_; }
  uint32_t rootChildCountForTest() const { return root_ ? lv_obj_get_child_count(root_) : 0; }
  std::string pageTitleForTest() const {
    return status_header_ ? status_header_->pageTitleForTest() : std::string{};
  }
  size_t selectedChannel() const { return selected_channel_; }
  size_t channelOffset() const { return channel_offset_; }
  size_t selectedContact() const { return selected_contact_; }
  size_t contactOffset() const { return contact_offset_; }
  const std::vector<Contact>& contacts() const { return contacts_; }
  size_t messageOffset() const { return message_offset_; }
  const std::string& statusForTest() const { return status_; }
  size_t selectedMessage() const { return selected_message_; }
  bool messageDetailOpen() const { return message_detail_open_; }
  bool detailHintVisible() const { return detail_hint_visible_; }
  int32_t detailScrollPosition() const;
  int composerHeight() const { return composer_height_; }
  int32_t editorScrollPosition() const { return textarea_ ? lv_obj_get_scroll_y(textarea_) : 0; }
  int32_t radioTextEntryVerticalScrollForTest() const {
    return (textarea_ && (screen_ == UiScreen::RadioSetupName ||
                          screen_ == UiScreen::RadioSetupManualScope))
        ? lv_obj_get_scroll_y(textarea_) : -1;
  }
  bool radioTextEntryLabelFitsForTest() const {
    if (!textarea_ || (screen_ != UiScreen::RadioSetupName &&
                       screen_ != UiScreen::RadioSetupManualScope)) return false;
    lv_area_t field{}, text{};
    lv_obj_get_coords(textarea_, &field);
    lv_obj_get_coords(lv_textarea_get_label(textarea_), &text);
    return text.y1 >= field.y1 + 2 && text.y2 <= field.y2 - 2;
  }
  bool singleLineInputLabelFitsForTest() const {
    if (!textarea_ || !((screen_ == UiScreen::ChannelManagement &&
          (channel_management_state_ == ChannelManagementState::NameEntry ||
           channel_management_state_ == ChannelManagementState::SharedKeyEntry)) ||
          screen_ == UiScreen::RepeaterPassword || screen_ == UiScreen::RadioSetupName ||
          screen_ == UiScreen::RadioSetupManualScope)) return false;
    lv_area_t field{}, text{};
    lv_obj_get_coords(textarea_, &field);
    lv_obj_get_coords(lv_textarea_get_label(textarea_), &text);
    return text.y1 >= field.y1 + 2 && text.y2 <= field.y2 - 2;
  }
  uint32_t editorCursorPosition() const {
    return textarea_ ? lv_textarea_get_cursor_pos(textarea_) : 0;
  }
  size_t messagePayloadByteCount() const;
  size_t messagePayloadByteLimit() const;
  size_t messageDraftByteLimit() const;
  size_t messagePayloadBytesRemaining() const;
  size_t messagePayloadBytesOver() const;
  bool messageMentionsLocalName(size_t index) const;
  size_t unreadCount(uint8_t channel_index) const {
    const auto found = unread_.find(channel_index);
    return found == unread_.end() ? 0 : found->second;
  }
  const std::string& draft() const { return draft_; }
  const std::string& status() const { return status_; }
  const std::vector<UiMessage>& messages() const;
  size_t messagePageLoadsForTest() const { return message_page_loads_; }
  void showComposerForTest();
  void setServiceState(const std::string& state, bool running, bool autostart,
                       bool operation_busy, bool controls_busy = false);
  ServiceAction takeServiceAction();
  size_t contactActionSelection() const { return contact_action_selection_; }
  size_t contactActionOffset() const { return contact_action_offset_; }
  size_t loginOptionSelection() const { return login_option_selection_; }
  size_t routeOffset() const { return route_offset_; }
  const SavedAdvertPath& savedAdvertPath() const { return saved_advert_path_; }
  AdvertPathLookup routeLookup() const { return route_lookup_; }
  const std::string& routeMessage() const { return route_message_; }
  const RepeaterStatus& repeaterStatus() const { return repeater_status_data_; }
  bool repeaterStatusHasData() const { return repeater_status_has_data_; }
  bool repeaterStatusStale() const { return repeater_status_stale_; }
  int32_t repeaterStatusScrollY() const { return repeater_status_scroll_y_; }
  const std::string& repeaterStatusMessage() const { return repeater_status_message_; }
  const std::vector<RepeaterNeighbour>& repeaterNeighbours() const { return repeater_neighbours_; }
  uint16_t repeaterNeighbourTotal() const { return repeater_neighbour_total_; }
  bool repeaterNeighboursStale() const { return repeater_neighbours_stale_; }
  const std::string& repeaterNeighboursMessage() const { return repeater_neighbours_message_; }
  int32_t repeaterNeighboursScrollY() const { return repeater_neighbours_scroll_y_; }
  std::string repeaterNeighbourLabel(size_t index) const;
  void setDisplaySleepTimeout(uint32_t seconds);
  uint32_t displaySleepTimeout() const { return display_sleep_timeout_seconds_; }
  bool takeDisplaySleepTimeoutChanged();
  RepeaterDiscoveryState repeaterDiscoveryState() const { return repeater_discovery_state_; }
  size_t repeaterDiscoveryCount() const { return repeater_discovery_results_.size(); }
  size_t repeaterDiscoverySelection() const { return repeater_discovery_selection_; }
  size_t repeaterDiscoveryOffset() const { return repeater_discovery_offset_; }
  const std::string& repeaterDiscoveryMessage() const { return repeater_discovery_message_; }
  std::string repeaterDiscoveryLabel(size_t index) const;
  ChannelManagementState channelManagementState() const { return channel_management_state_; }
  size_t channelManagementSelection() const { return channel_management_selection_; }
  const std::string& channelNameEntry() const { return channel_name_entry_; }
  const std::vector<Channel>& channelsForTest() const { return channels_; }
  uint8_t channelSlotCount() const { return channel_slot_count_; }
  const RadioSetupSettings& radioSetupLiveForTest() const { return radio_setup_live_; }
  const RadioSetupSettings& radioSetupPendingForTest() const { return radio_setup_pending_; }
  const std::vector<RadioScopeChoice>& radioScopeChoicesForTest() const { return radio_scope_choices_; }
  size_t radioScopeDiscoveredForTest() const { return radio_scope_discovered_count_; }
  bool radioScopeDiscoveryActiveForTest() const { return radio_setup_scan_active_; }
  size_t radioScopeResolvedForTest() const { return radio_scope_resolved_count_; }
  size_t radioScopeRequestsSentForTest() const { return radio_scope_requests_sent_; }
  size_t radioScopeValidRepliesForTest() const { return radio_scope_valid_replies_; }
  size_t radioScopeNoScopeRepliesForTest() const { return radio_scope_no_scope_replies_; }
  size_t radioScopeNoRepliesForTest() const { return radio_scope_no_reply_count_; }
  size_t radioScopeQueryErrorsForTest() const { return radio_scope_query_errors_; }
  size_t radioScopeInvalidRepliesForTest() const { return radio_scope_invalid_replies_; }
  size_t contactCountForTest() const { return contacts_.size(); }
  const std::string& radioScopeOutcomeForTest() const { return radio_scope_outcome_key_; }
  uint32_t radioScopePendingTagForTest() const { return radio_scope_pending_tag_; }
  size_t radioScopeSelectionForTest() const { return radio_scope_selection_; }
  size_t radioScopePageOffsetForTest() const { return radio_scope_page_offset_; }
  const std::string& radioSetupResultForTest() const { return radio_setup_result_; }
  const std::string& radioSetupDetailsForTest() const { return radio_setup_error_; }
  const std::string& radioSetupNameEntryForTest() const { return radio_setup_name_entry_; }
  size_t radioProfileSelectionForTest() const { return radio_profile_selection_; }
  size_t radioProfileOffsetForTest() const { return radio_profile_offset_; }
  size_t radioProfileCountForTest() const;
  size_t radioHashSelectionForTest() const { return radio_hash_selection_; }
  const std::string& radioScopeEntryForTest() const { return radio_scope_entry_; }
  void expireRadioScopeQueryForTest() {
    radio_scope_query_deadline_ = std::chrono::steady_clock::now();
    pollCompanion(0);
  }
  bool serviceRowVisibleForTest(size_t index) const {
    if (screen_ != UiScreen::Service || !content_) return false;
    const int row_y = 1 + static_cast<int>(index) * 26 -
        static_cast<int>(lv_obj_get_scroll_y(content_));
    return row_y >= 0 && row_y + 25 <= lv_obj_get_height(content_);
  }
  bool radioSetupActiveForTest() const { return radio_setup_active_; }
  const RadioSetupSettings& radioProfileDraftForTest() const { return radio_profile_editor_draft_; }
  size_t radioProfileFieldForTest() const { return radio_profile_editor_field_; }
  bool radioProfileEditingFieldForTest() const { return radio_profile_field_editing_; }
  const std::string& radioProfileErrorForTest() const { return radio_profile_error_; }

 private:
  std::string tr(std::string_view key) const { return uiText(language_, key); }
  std::string trKnown(const std::string& text) const { return uiTranslateKnownEnglish(language_, text); }
  void render();
  void renderChannels();
  void renderChannelManagement();
  void renderContacts();
  void renderContactActions();
  void renderContactRoute();
  void renderRepeaterLogin();
  void renderRepeaterPassword();
  void renderLoginTimeoutActions();
  void renderResetPathConfirm();
  void renderRepeaterStatus();
  void renderRepeaterNeighbours();
  void renderGnssStatus();
  void renderSharePositionDestinations();
  void renderSharePositionConfirm();
  void renderSharePositionWaiting();
  void renderSharePositionResult();
  void renderAdvertLocationChoice();
  void renderAdvertLocationWaiting();
  void renderAdvertLocationFallback();
  void renderConversation();
  void renderService();
  void renderCompanionMenu();
  void renderGpsMenu();
  void renderRadioSetupMenu();
  void renderRadioProfileOptions();
  void renderKeyboardSettings();
  void renderLanguageSettings();
  void renderThemeSettings();
  void renderAbout();
  void renderRadioSetup();
  void renderRadioProfileEditor();
  void renderRadioProfileConfirm();
  void renderRadioProfileResult();
  void renderTools();
  void renderRepeaterDiscovery();
  bool beginRadioSetup(bool fresh_wizard = false, bool network_only = false);
  bool beginRadioProfileEditor(bool standalone);
  void finishRadioProfileEditor();
  void cancelRadioProfileEditor();
  bool commitRadioProfileField();
  void applyStandaloneRadioProfile();
  void cancelRadioSetup(bool restore_early_profile);
  void beginRadioScopeScan();
  void finishRadioScopeScan();
  void sendNextRadioScopeQuery();
  void handleRadioScopeResponse(const Event& event);
  void applyRadioSetup();
  void enterRadioSetupReview();
  void startRepeaterDiscovery();
  void handleRepeaterDiscoveryEvent(const Event& event);
  void openSelectedChannel();
  void beginAddChannel();
  void beginRemoveChannel();
  void savePendingChannel(bool generated_key);
  void completeChannelRemoval();
  int findFreeChannelSlot() const;
  bool refreshChannelsFromCompanion(std::string& error);
  void handleChannelManagementKey(UiKey key);
  void openSelectedContact();
  void openSelectedContactActions();
  void querySavedAdvertPath();
  std::vector<std::string> contactActionLabels() const;
  void activateContactAction();
  void loadRepeaterLogin();
  void openLoginOptions(bool changing);
  void startRepeaterLogin(const std::string& password, RepeaterPasswordChoice choice,
                          bool remember, bool from_saved);
  void handleLoginEvent(const Event& event);
  void resetRepeaterPath(bool retry_after_reset);
  void requestRepeaterStatus();
  void handleRepeaterStatusEvent(const Event& event);
  void requestRepeaterNeighbours(uint16_t offset = 0);
  void handleRepeaterNeighboursEvent(const Event& event);
  void requestGnssStatus();
  void requestSetupGpsStatus();
  void toggleSetupGps();
  void handleGnssStatusEvent(const Event& event);
  void beginSharePosition();
  void chooseShareDestination();
  void confirmSharePosition();
  void requestShareGnssStatus();
  void handleShareGnssStatus(const GnssStatus& status);
  void startShareGpsOneShot();
  void cancelSharePosition(const char* result_key, bool return_to_tools = true);
  void sendSharePosition(const GnssStatus& status);
  bool freshShareFix(const GnssStatus& status) const;
  void beginAdvertLocationChoice(bool flood);
  void chooseAdvertLocationOption();
  void beginAdvertLocationWait();
  void requestAdvertGnssStatus();
  void handleAdvertGnssStatus(const GnssStatus& status);
  std::optional<std::pair<double, double>> cachedFreshGnssLocation() const;
  void startAdvertGpsOneShot();
  void showAdvertNoFix();
  void cancelAdvertLocation();
  void stopTemporaryAdvertGps();
  void sendAdvertWithLocation(const std::optional<std::pair<double, double>>& location);
  void saveLoginAfterSuccess();
  void sendDraft();
  void drainIncomingQueue();
  void appendIncoming(const IncomingMessage& message);
  void sortContactsByActivity(const std::string& preserve_public_key = {},
                              bool capture_current_selection = true);
  uint32_t contactActivityTimestamp(const Contact& contact) const;
  bool noteAdvertActivity(const std::vector<uint8_t>& public_key, uint32_t local_timestamp);
  void saveDraftFromWidget();
  void loadPersistentChannels(bool preserve_session = false);
  void persistChannel(uint8_t channel_index);
  void persistDirect(const std::string& public_key);
  size_t messageCount() const;
  const UiMessage& messageAt(size_t index) const;
  void invalidateMessagePage();
  bool ensureDirectHistory(const std::string& public_key);
  void refreshDirectDeliveryStates();
  void setFocus(bool composer);
  size_t visibleMessageRows() const;
  void updateCompositionCursor();
  void updateMessageByteIndicator();
  std::string currentDraftKey() const;
  void moveMessageSelection(int direction);
  void scrollMessageDetail(int direction, bool page = false);

  CompanionTools& companion_;
  KeyboardLayoutStore keyboard_layout_store_;
  LanguageStore language_store_;
  ThemeStore theme_store_;
  ChannelHistoryStore history_store_;
  DirectMessageHistoryStore direct_history_store_;
  RepeaterLoginStore repeater_login_store_;
  std::string app_version_ = appVersionFromReleaseManifest();
  std::vector<Channel> channels_;
  uint8_t channel_slot_count_ = 8;
  std::vector<Contact> contacts_;
  std::vector<RepeaterDiscoveryReply> repeater_discovery_results_;
  bool repeater_discovery_truncated_ = false;
  std::map<uint8_t, std::vector<UiMessage>> history_;
  std::map<uint8_t, size_t> unread_;
  std::map<std::string, std::vector<UiMessage>> direct_history_;
  std::map<uint8_t, ChannelHistoryIndex> channel_history_indexes_;
  std::map<std::string, DirectMessageHistoryIndex> direct_history_indexes_;
  std::map<uint64_t, std::pair<std::string, size_t>> direct_diagnostic_locations_;
  std::map<std::string, size_t> direct_unread_;
  std::map<std::string, std::string> session_drafts_;
  std::map<std::string, std::string> preserved_snapshot_drafts_;
  std::map<uint8_t, std::string> channel_config_keys_;
  std::map<uint8_t, std::string> loaded_history_keys_;
  mutable std::vector<UiMessage> message_page_cache_;
  mutable std::vector<UiMessage> messages_test_cache_;
  mutable std::string message_page_key_;
  mutable size_t message_page_start_ = 0;
  mutable uint64_t message_page_loads_ = 0;
  uint64_t seen_event_overflow_count_ = 0;
  lv_display_t* display_ = nullptr;
  lv_obj_t* root_ = nullptr;
  lv_obj_t* content_ = nullptr;
  lv_obj_t* footer_ = nullptr;
  std::unique_ptr<CompactStatusHeader> status_header_;
  lv_obj_t* textarea_ = nullptr;
  lv_obj_t* focus_target_ = nullptr;
  lv_obj_t* detail_scroll_ = nullptr;
  lv_obj_t* detail_hint_ = nullptr;
  lv_obj_t* composition_cursor_ = nullptr;
  lv_obj_t* message_bytes_label_ = nullptr;
  lv_obj_t* editor_hint_label_ = nullptr;
  UiScreen screen_ = UiScreen::Channels;
  UiScreen return_screen_ = UiScreen::Channels;
  size_t selected_channel_ = 0;
  size_t channel_offset_ = 0;
  ChannelManagementState channel_management_state_ = ChannelManagementState::AddTypeChoice;
  size_t channel_management_selection_ = 0;
  uint8_t channel_remove_index_ = 0;
  std::string channel_name_entry_;
  std::string channel_pending_name_;
  std::vector<uint8_t> channel_pending_secret_;
  std::string channel_generated_secret_hex_;
  std::string channel_notice_key_;
  std::string channel_notice_detail_;
  std::string channel_secret_entry_;
  bool channel_add_is_hashtag_ = true;
  bool channel_notice_error_ = false;
  size_t selected_contact_ = 0;
  size_t contact_offset_ = 0;
  size_t contact_action_selection_ = 0;
  size_t contact_action_offset_ = 0;
  size_t tools_selection_ = 0;
  std::vector<SharePositionDestination> share_destinations_;
  size_t share_destination_selection_ = 0;
  size_t share_destination_offset_ = 0;
  SharePositionDestination share_destination_;
  size_t share_confirm_selection_ = 1; // Cancel is selected until explicitly moved to Send.
  std::string share_result_key_;
  std::string share_result_detail_;
  bool share_temporary_gps_ = false;
  bool share_gps_on_before_ = false;
  bool share_gps_preference_on_ = false;
  bool share_initial_status_seen_ = false;
  bool share_active_ = false;
  bool share_send_started_ = false;
  bool share_status_pending_ = false;
  bool share_command_pending_ = false;
  std::chrono::steady_clock::time_point share_deadline_{};
  std::chrono::steady_clock::time_point share_command_deadline_{};
  std::chrono::steady_clock::time_point share_next_poll_{};
  size_t advert_location_selection_ = 2; // Cancel is the safe default.
  size_t advert_fallback_selection_ = 1; // Cancel is the safe default.
  bool advert_flood_mode_ = false;
  bool advert_location_active_ = false;
  bool advert_send_started_ = false;
  bool advert_temporary_gps_ = false;
  bool advert_status_pending_ = false;
  bool advert_command_pending_ = false;
  bool advert_initial_status_seen_ = false;
  bool advert_gps_was_on_ = false;
  std::chrono::steady_clock::time_point advert_location_deadline_{};
  std::chrono::steady_clock::time_point advert_command_deadline_{};
  std::chrono::steady_clock::time_point advert_next_poll_{};
  std::optional<GnssStatus> gnss_status_;
  std::string gnss_status_error_;
  bool gnss_request_pending_ = false;
  bool setup_gps_status_pending_ = false;
  bool setup_gps_action_pending_ = false;
  bool setup_gps_enabled_ = false;
  bool setup_gps_busy_ = false;
  bool setup_gps_error_ = false;
  std::chrono::steady_clock::time_point setup_gps_deadline_{};
  std::chrono::steady_clock::time_point gnss_request_deadline_{};
  std::chrono::steady_clock::time_point gnss_next_refresh_{};
  std::chrono::steady_clock::time_point gnss_last_response_{};
  lv_obj_t* gnss_age_label_ = nullptr;
  std::string tools_result_key_;
  bool tools_result_error_ = false;
  size_t repeater_discovery_selection_ = 0;
  size_t repeater_discovery_offset_ = 0;
  uint32_t repeater_discovery_tag_ = 0;
  RepeaterDiscoveryState repeater_discovery_state_ = RepeaterDiscoveryState::Idle;
  std::string repeater_discovery_message_;
  std::chrono::steady_clock::time_point repeater_discovery_deadline_{};
  size_t route_offset_ = 0;
  size_t route_selected_hop_ = 0;
  AdvertPathLookup route_lookup_ = AdvertPathLookup::NotFound;
  SavedAdvertPath saved_advert_path_;
  std::string route_contact_key_;
  std::string route_contact_name_;
  std::string route_message_;
  size_t login_option_selection_ = 0;
  std::string login_custom_password_;
  enum class RepeaterLoginState { Options, Waiting, Success, UnexpectedResponse, Timeout, CommandError,
                                  ResetConfirm, ResetDone };
  enum class RepeaterStatusState { Idle, LoginRequired, Waiting, Ready, Timeout, CommandError, InvalidResponse };
  RepeaterStatusState repeater_status_state_ = RepeaterStatusState::Idle;
  RepeaterStatus repeater_status_data_;
  std::string repeater_status_message_;
  std::string repeater_status_contact_key_;
  std::vector<uint8_t> pending_status_public_key_;
  std::chrono::steady_clock::time_point repeater_status_deadline_{};
  uint64_t repeater_status_min_event_sequence_ = 0;
  uint32_t repeater_status_timeout_ms_ = 0;
  int32_t repeater_status_scroll_y_ = 0;
  bool repeater_status_has_data_ = false;
  bool repeater_status_stale_ = false;
  enum class RepeaterNeighboursState { Idle, LoginRequired, Waiting, Ready, Empty, Timeout, CommandError, InvalidResponse };
  RepeaterNeighboursState repeater_neighbours_state_ = RepeaterNeighboursState::Idle;
  std::vector<RepeaterNeighbour> repeater_neighbours_;
  uint16_t repeater_neighbour_total_ = 0;
  std::string repeater_neighbours_message_;
  std::string repeater_neighbours_contact_key_;
  uint16_t repeater_neighbours_pending_offset_ = 0;
  uint32_t repeater_neighbours_pending_tag_ = 0;
  uint32_t repeater_neighbours_timeout_ms_ = 0;
  uint64_t repeater_neighbours_min_event_sequence_ = 0;
  std::chrono::steady_clock::time_point repeater_neighbours_deadline_{};
  int32_t repeater_neighbours_scroll_y_ = 0;
  bool repeater_neighbours_has_data_ = false;
  bool repeater_neighbours_stale_ = false;
  bool repeater_neighbours_has_more_ = false;
  std::set<std::string> logged_in_repeater_keys_;
  RepeaterLoginState repeater_login_state_ = RepeaterLoginState::Options;
  RepeaterPasswordChoice login_choice_ = RepeaterPasswordChoice::Empty;
  SavedRepeaterLogin saved_repeater_login_;
  std::string login_password_;
  std::string login_status_;
  std::string login_role_;
  std::chrono::steady_clock::time_point login_deadline_{};
  bool saved_repeater_login_found_ = false;
  bool login_custom_remember_ = false;
  bool login_custom_remember_focus_ = false;
  bool login_changing_ = false;
  bool login_from_saved_ = false;
  bool login_outstanding_ = false;
  uint64_t login_min_event_sequence_ = 0;
  std::vector<uint8_t> ambiguous_login_public_key_;
  size_t timeout_retry_selection_ = 0;
  LoginRequestResult last_login_request_;
  std::vector<uint8_t> pending_login_public_key_;
  size_t message_offset_ = 0;
  size_t reading_message_offset_before_composer_ = 0;
  size_t message_selection_before_composer_ = 0;
  bool has_reading_offset_snapshot_ = false;
  size_t selected_message_ = 0;
  size_t service_selection_ = 0;
  size_t companion_menu_selection_ = 0;
  size_t gps_menu_selection_ = 0;
  size_t radio_setup_menu_selection_ = 0;
  size_t radio_setup_selection_ = 0;
  size_t radio_profile_selection_ = 0;
  size_t radio_profile_offset_ = 0;
  size_t radio_hash_selection_ = 0;
  size_t radio_profile_editor_field_ = 0;
  size_t radio_profile_option_selection_ = 0;
  size_t radio_profile_option_offset_ = 0;
  int radio_profile_error_field_ = -1;
  size_t radio_scope_selection_ = 0;
  size_t radio_scope_page_offset_ = 0;
  bool radio_scope_dispatch_pending_ = false;
  size_t radio_review_offset_ = 0;
  RadioSetupSettings radio_setup_live_;
  RadioSetupSettings radio_setup_pending_;
  RadioSetupSettings radio_setup_early_original_;
  RadioSetupSettings radio_profile_editor_draft_;
  std::vector<RadioScopeChoice> radio_scope_choices_;
  std::vector<RadioScopeTarget> radio_scope_targets_;
  std::vector<std::string> radio_scope_seen_prefixes_;
  std::vector<std::string> radio_scope_queried_public_keys_;
  size_t radio_scope_target_index_ = 0;
  size_t radio_scope_discovered_count_ = 0;
  size_t radio_scope_resolved_count_ = 0;
  size_t radio_scope_requests_sent_ = 0;
  size_t radio_scope_valid_replies_ = 0;
  size_t radio_scope_no_scope_replies_ = 0;
  size_t radio_scope_no_reply_count_ = 0;
  size_t radio_scope_query_errors_ = 0;
  size_t radio_scope_invalid_replies_ = 0;
  uint32_t radio_scope_pending_tag_ = 0;
  std::vector<uint8_t> radio_scope_pending_key_;
  std::string radio_scope_pending_name_;
  std::string radio_scope_outcome_key_;
  std::string radio_scope_query_error_;
  bool radio_setup_active_ = false;
  bool radio_profile_editor_standalone_ = false;
  bool radio_profile_field_editing_ = false;
  bool radio_profile_result_return_confirm_ = false;
  bool radio_setup_fresh_wizard_ = false;
  bool radio_setup_network_only_ = false;
  bool radio_setup_early_profile_applied_ = false;
  bool radio_setup_scan_active_ = false;
  bool radio_setup_queries_pending_ = false;
  size_t radio_scope_queries_outstanding_ = 0;
  std::chrono::steady_clock::time_point radio_scope_query_deadline_{};
  std::string radio_setup_name_entry_;
  std::string radio_scope_entry_;
  std::string radio_setup_error_;
  std::string radio_setup_result_;
  std::string radio_profile_entry_;
  std::string radio_profile_error_;
  std::string radio_profile_result_;
  std::string radio_setup_marker_path_;
  std::string radio_setup_pending_marker_path_;
  size_t keyboard_layout_selection_ = 0;
  KeyboardLayout keyboard_layout_ = KeyboardLayout::US;
  std::string keyboard_layout_status_;
  size_t language_selection_ = 0;
  UiLanguage language_ = kEnglishLanguage;
  std::string language_status_;
  size_t theme_selection_ = 0;
  UiTheme theme_ = UiTheme::Default;
  std::string theme_status_;
  bool composer_focused_ = false;
  bool message_detail_open_ = false;
  bool editor_return_to_detail_ = false;
  bool direct_conversation_ = false;
  bool detail_hint_visible_ = false;
  bool queue_drain_active_ = false;
  bool service_overlay_ = false;
  bool render_pending_ = false;
  bool service_controls_busy_ = false;
  uint64_t render_generation_ = 0;
  int32_t detail_scroll_position_ = 0;
  int composer_y_ = 117;
  int composer_height_ = 26;
  std::chrono::steady_clock::time_point detail_hint_deadline_{};
  std::string draft_;
  // Channel reply drafts are scoped by their exact sender name. The empty
  // value selects the ordinary channel draft; DMs continue to use the peer key.
  std::string active_reply_sender_;
  std::string direct_contact_key_;
  std::vector<uint8_t> companion_public_key_;
  std::string local_node_name_;
  mutable std::string status_ = "TCP companion";
  bool companion_ready_ = false;
  std::function<void(const char*)> incoming_message_activity_;
  uint32_t display_sleep_timeout_seconds_ = DisplaySleepControl::kDefaultTimeoutSeconds;
  bool display_sleep_timeout_changed_ = false;
  std::string service_state_text_ = "Checking service";
  bool service_running_ = false;
  bool service_autostart_ = false;
  bool service_busy_ = false;
  ServiceAction service_action_ = ServiceAction::None;
};

// Converts real Linux evdev records to the Cardputer's navigation/text model.
// On Cardputer Zero, F/X/Z/C are directional in reading screens and ordinary
// text while composing. Linux arrow keycodes (including kernel-translated Fn
// chords) are accepted as navigation keys.
class EvdevKeyboard {
 public:
  bool openDevice(const std::string& path, std::string& error);
  void close();
  void poll(CompanionUi& ui, DisplaySleepControl* display_sleep = nullptr);
  bool dispatchKeyEvent(int code, int value, bool shift, bool compose, CompanionUi& ui,
                       bool fn = false, DisplaySleepControl* display_sleep = nullptr);
  static bool keyEvent(int code, int value, bool shift, bool compose, CompanionUi& ui,
                       bool fn = false, bool alt = false,
                       KeyboardLayout layout = KeyboardLayout::US);
 private:
  int fd_ = -1;
  bool shift_ = false;
  bool caps_lock_ = false;
  bool enter_down_ = false;
  bool wake_gesture_suppressing_ = false;
  bool left_alt_ = false;
  std::vector<int> held_keys_;
};

// Headless simulator display used by automated interaction tests and screenshots.
bool createSimulatorDisplay();
bool saveSimulatorScreenshot(const std::string& path);
void destroySimulatorDisplay();

} // namespace meshcore_linux

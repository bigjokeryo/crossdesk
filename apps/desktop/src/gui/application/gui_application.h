/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-04
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _GUI_APPLICATION_H_
#define _GUI_APPLICATION_H_

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include <remote_action.h>

#include "application/signal_connection_indicator.h"
#include "rendering/video_geometry.h"
#include "runtime/account_contacts_cache.h"
#include "runtime/cursor_state_provider.h"
#include "runtime/gui_runtime.h"
#include "runtime/server_trust.h"

namespace crossdesk {

class UpdateChecker;
namespace updater { class Controller; }

// Slint application shell. GuiRuntime remains the owner of transport, media,
// device, clipboard, transfer and settings behavior.
class GuiApplication final : private GuiRuntime {
public:
  explicit GuiApplication(std::unique_ptr<ConfigCenter> config = nullptr);
  ~GuiApplication();

  int Run(bool login_launch = false);
#ifdef _WIN32
  int RunUnattended(void* stop_event, void* heartbeat);
#endif

private:
  struct SlintUi;
  struct StreamView;
  StreamView* FindStreamView(const std::string& id);
  struct CursorDeliveryState {
    CursorState last_sent{};
    bool has_sent = false;
    bool feedback_pending = false;
    std::chrono::steady_clock::time_point last_sent_time{};
  };

  void InitializeLogger();
  bool InitializeSettings();
  void LoadHistoryWorkspace();
  bool InitializeSDL();
  void InitializeModules();
  void InitializeUi();
  void InitializeSystemTray();
  void PresentInitialMainWindow();
  void ShowMainWindow(const std::string& activation_token = {});
  bool MinimizeMainWindowToTray();
  void BindMainCallbacks(bool gallery_window = false);
  void BindTrustedDeviceCallbacks(bool gallery_window = false);
  void BindStreamCallbacks(StreamView& view);
  void Tick();
  void UpdateTickInterval();
#ifdef _WIN32
  void TickLocalHost();
  void PollHostPresence(uint64_t now);
  std::unique_ptr<ServiceQueryWorker> host_presence_worker_;
  uint64_t next_host_presence_query_ = 0;
  std::optional<bool> service_host_online_;
  bool service_host_in_other_session_ = false;
#endif
  void PollUpdateCheck();
  void ExportDiagnosticLogs();
  void PollDiagnosticExport();
  void ShareLocalCursorState();
  bool RequestPasswordChange(const std::string &password);
  // Dual-password support: temporary (6 alnum) and permanent (complex).
  bool SetPermanentPassword(const std::string& password);
  bool SetPasswordPolicy(int rotate_minutes, bool rotate_after_session);
  void HandlePasswordChangeResult();
  void HandleCredentialRecovery();
  void SyncMainWindow();
  void ShowGalleryWindow();
  void CloseGalleryWindow();
  void SyncWindowGeometry(bool gallery_window);
  void ToggleGalleryFullscreen();
  void RestoreWindowGeometry(bool before_show = false,
                             bool gallery_window = false);
  void SyncGallery();
  // Mirrors the self-hosted server address book into the wall. Runs before
  // SyncGallery() so a revision change lands in the same frame.
  void SyncAccountContacts();
  // Projects the address book into the dedicated contacts panel: search, group
  // filter, ordering and the two sections are applied here so Slint only draws.
  void SyncContactPanel();
  // Gives this device its OS name in the address book on the first login that
  // delivered an unnamed self entry, so other clients do not show the id.
  void NameThisDeviceInAddressBook();
  // Signs the self-hosted account out: closes remote sessions, drops the device
  // login ticket, the saved account credentials and the cached address book,
  // then reconnects the signaling session so the puzzle gate runs again. The
  // server address, the device key and the local connection history stay.
  void SignOutAccount();
  // True while the account address book, rather than the local history, should
  // supply the "Recent connections" panel.
  bool AccountContactsMode() const;
  // The bare 9-digit id of this device; ActiveIdentity() also carries the
  // password suffix used by the signaling login.
  std::string SelfDeviceId() const;
  void GalleryAction(const std::string& action, const std::string& value,
                     bool gallery_window = true);
  bool AddGalleryDevice(const std::string& id, const std::string& password,
                        const std::string& group, bool remember_password, bool direct = false);
  bool ImportGalleryRecent(const std::string& group);
  void DeviceGroupAction(const std::string& action, const std::string& value,
                         bool gallery_window);
  bool SaveDeviceGroups(const std::string& new_group, bool gallery_window);
  bool RenameGroup(const std::string& old_name, const std::string& new_name,
                   bool gallery_window);
  bool DeleteGroup(const std::string& name);
  void ReleasePressedInput(bool preserve_local_ui = false);
  void ReleasePressedMouseButtons();
  void ReleaseControl(bool preserve_local_ui = false);
  void SyncAudioPlayback();
  void SaveGalleryWindowState();
  void SyncAnnouncements();
  void SyncConnectionDialog();
  void SyncCaptchaDialog();
  void SubmitCaptcha(float tile_x);
  void RefreshCaptcha();
  void CancelCaptcha();
  std::string CaptchaBaseUrl() const;
  bool SelfHostServerEndpoint(std::string* host, int* port) const;
  void SyncServerTrust();
#ifdef _WIN32
  void ShowServerTrustPrompt(const ServerTrustInfo& info);
#endif
  void SyncPlatformDialogs();
  void SyncStreamWindows();
  void InitializeStreamWindow(StreamView& view);
  void SyncStreamWindow(StreamView& view);
  void ShowStreamWindow(const std::shared_ptr<RemoteSession>& session);
#if defined(__APPLE__)
  void ShowWindowForDockReopen();
#endif
  void SyncStreamVideoFrame(StreamView& view, std::optional<double> timer_lateness_ms);
  void SyncSessionVideoStats();
  void ScheduleNextVideoFrame();
  void PresentPendingVideoFrame(std::optional<double> timer_lateness_ms = std::nullopt);
  // Posted from a decoder thread when a frame becomes presentable. Coalesces
  // multiple wakeups into one event-loop task so a busy UI cannot queue work
  // faster than it drains it.
  void RequestVideoPresent();
  void UpdateVideoFrameScheduler();
  void SyncStreamKeyboardFocus();
  bool RequestWindowFullscreen(StreamView& view);
  bool WindowFullscreenKeyDown();
  void SetStreamKeyboardFocus(StreamView& view, bool focused);
  bool AcceptStreamInput(StreamView& view);
  void SyncIncomingControllers();
  void SyncTrustedDevices();
  void SyncFileTransferNotifications();
  void SyncClipboardFileNotification();
  void OpenFileManager(const std::string& remote);
  std::string SessionDisplayName(const std::string& remote);
  void CancelFileTransfer(uint32_t file_id);
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  void SyncXWaylandWindowActivation();
#endif
  void UpdateLocalization();
  void ResetSettingsUi(bool gallery_window = false);
  void SyncMacosModifierSwapSetting();
  bool ValidateSelfHostedSettingsFromUi(bool gallery_window = false);
  bool SaveSettingsFromUi(bool gallery_window = false);
  bool PersistSettingsFromUi(bool gallery_window);
  void StopIdConnections();
  bool CanChangeIpOnlyPolicy() const;
  bool SaveIpOnlyPolicy(bool only);
  void SyncIpOnlyPolicyUi();
#if _WIN32
  uint64_t next_ip_only_conflict_check_ = 0;
  bool ip_only_conflict_ = false;
#endif
  void ApplySettingsFromConfig(bool reconnect);
#if _WIN32 && CROSSDESK_PORTABLE
  void CheckPortableWindowsService();
  void StartPortableWindowsServiceInstall();
  void JoinPortableWindowsServiceInstallThread();
#endif
  void ConnectFromUi(const std::string &remote_id);
  void DisconnectSession(const std::string &remote_id);
  void CloseDisconnectedSessions();
  void ResetPointerMotion();
  std::optional<VideoPoint> MapRemotePointer(RemoteSession& session, float x, float y);
  void SyncPointerShift(bool shift);
  void SendPointerInput(int button, int kind, float x, float y, bool shift);
  void SendScrollInput(float delta_x, float delta_y, float x, float y, bool shift);
  void SendKeyInput(const std::string &text, bool pressed, bool control,
                    bool alt, bool shift, bool meta);
  void Cleanup();

  void OpenFileDialog(const std::string& title,
                      std::function<void(std::string)> completion);
#if _WIN32
  void PollReceiveFolderDialog();
  void CancelReceiveFolderDialog();
#endif
  bool OpenUrl(const std::string &url);

  std::unique_ptr<SlintUi> ui_;
  std::unique_ptr<UpdateChecker> update_checker_;
#if CROSSDESK_HAS_UPDATER
  std::unique_ptr<updater::Controller> updater_;
#endif
  CursorStateProvider cursor_state_provider_;
  std::unordered_map<std::string, CursorDeliveryState>
      cursor_delivery_states_;
  uint32_t cursor_state_sequence_ = 0;
  std::chrono::steady_clock::time_point next_video_frame_time_{};
  std::chrono::steady_clock::time_point last_video_frame_gap_log_time_{};
  std::atomic<bool> video_present_queued_{false};
  std::atomic<bool> video_present_enabled_{false};
  SignalConnectionIndicator signal_connection_indicator_;
  // Set when the user dismisses the device login puzzle; cleared by an explicit
  // connect or signal reconnect request.
  bool captcha_suppressed_ = false;
  // Connection request parked while the device login waited for the puzzle.
  std::optional<std::string> captcha_pending_connect_;
  // Address book of the self-hosted server account, mirrored into the wall.
  std::unique_ptr<AccountContactsCache> account_contacts_cache_;
  std::vector<DeviceLogin::AccountContact> account_contacts_;
  std::unordered_map<std::string, DeviceLogin::AccountContact>
      account_contact_index_;
  std::uint64_t account_contacts_revision_ = 0;
  std::string account_contacts_server_;
  std::string account_contacts_account_;
  // Empty groups created in the panel. The server only stores a group on a
  // device, so these live in the cache file next to the book.
  std::vector<std::string> account_contact_groups_;
  std::chrono::steady_clock::time_point next_contact_sync_time_{};
  // Throttles the one-shot presence snapshot that backs up the server pushes.
  std::chrono::steady_clock::time_point next_presence_query_time_{};
  // Signature of the last contacts panel model, to skip rebuilding it when
  // neither the book nor the filter changed.
  std::string contact_panel_signature_;
  // Applies an edit made in the panel to the mirrored book and its cache.
  void UpdateAccountContactLocally(
      const std::string& device_id, const std::optional<std::string>& alias,
      const std::optional<std::string>& group);
  // Drops one entry from the mirrored book and the cache after the server
  // accepted the removal or revocation.
  void RemoveAccountContactLocally(const std::string& device_id);
  // Renames every entry in one group; the server has no group rename message.
  void RenameAccountContactsGroup(const std::string& from,
                                  const std::string& to);
  // Creates an empty group the user can then fill from the device menu.
  bool CreateContactGroup(const std::string& name);
  // Renames every device of one group back to the ungrouped state and drops the
  // group itself.
  void RemoveAccountContactsGroup(const std::string& group);
  // Persists the book plus the local empty groups.
  void SaveAccountContactsCache();
  // Returns the contact of a device, or nullptr for ids the server did not list.
  const DeviceLogin::AccountContact* FindAccountContact(
      const std::string& id) const;
  // Applies one address book snapshot: indexes it and enrolls account members on
  // the wall, skipping locally removed devices and this machine.
  void ApplyAccountContacts(
      const std::vector<DeviceLogin::AccountContact>& contacts);
  // Set while the solved puzzle ticket is being handed to the persistent host.
  bool captcha_ticket_pending_ = false;
  // Self-hosted servers sign their own certificates. The SYSTEM host can only
  // verify them when the root is installed in the machine trust store, so the
  // GUI (which owns the UAC elevation) checks it once and offers to install it.
  struct ServerTrustTask {
    uint64_t epoch = 0;
    std::future<ServerTrustResult> result;
  };
  std::optional<ServerTrustTask> server_trust_task_;
  uint64_t server_trust_epoch_ = 0;
  bool server_trust_prompted_ = false;
  int server_trust_failures_ = 0;
  std::chrono::steady_clock::time_point server_trust_retry_at_{};
#if (defined(__linux__) && !defined(__OHOS__)) && !defined(__APPLE__)
  bool use_xwayland_gui_ = false;
  bool use_x11_custom_titlebar_ = false;
#endif
};

} // namespace crossdesk

#endif

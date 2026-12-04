// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ayu_settings.h"

#include "lang_auto.h"
#include "tray.h"
#include "ayu/ayu_ui_settings.h"
#include "ayu/ayu_worker.h"
#include "ayu/features/streamer_mode/streamer_mode.h"
#include "ayu/ui/ayu_logo.h"
#include "base/timer.h"
#include "core/application.h"
#include "features/filters/filters_cache_controller.h"
#include "features/translator/ayu_translator.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "platform/platform_translate_provider.h"
#include "rpl/combine.h"
#include "window/window_controller.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>
#include <QApplication>
#include <algorithm>
#include <array>
#include <cmath>

using json = nlohmann::json;

namespace {

constexpr auto kSaveSettingsDelay = crl::time(500);
constexpr auto kExportSchemaVersion = 1;
constexpr auto kMaxImportSettingsBytes = qsizetype(5 * 1024 * 1024);

bool settingsDirty = false;
bool settingsLoaded = false;
std::unique_ptr<base::Timer> saveTimer;

QString getSettingsPath() {
	return cWorkingDir() + u"tdata/ayu_settings.json"_q;
}

void stripForbiddenSecretKeys(json &object) {
	if (!object.is_object()) {
		return;
	}
	constexpr auto kForbidden = std::array{
		"llmApiKeys",
		"deepLApiKey",
		"deepLFreeApiKey",
		"googleCloudTransKey",
		"apiKey",
		"apiKeys",
		"passcodeHash",
		"passcodeSalt",
		"token",
		"secret",
	};
	for (const auto *key : kForbidden) {
		object.erase(key);
	}
	for (auto &[key, value] : object.items()) {
		if (value.is_object()) {
			stripForbiddenSecretKeys(value);
		}
	}
}

void repaintApp() {
	for (QWidget *widget : QApplication::allWidgets()) {
		widget->update();
	}
}

void applyRuntimeSideEffects(
		const AyuSettings &settings,
		bool badgeChanged) {
	AyuWorker::scheduleCheck();
	FiltersCacheController::invalidateFilteredMessages();
	FiltersCacheController::fireUpdate();
	AyuFeatures::StreamerMode::apply(settings.streamerMode());
	Ayu::Translator::TranslateManager::resetCache();
	AyuUiSettings::setMonoFont(settings.monoFont());
	AyuUiSettings::setWideMultiplier(settings.wideMultiplier());
	AyuUiSettings::setMaterialSwitches(settings.materialSwitches());
	AyuUiSettings::setAvatarCorners(settings.avatarCorners());
	if (badgeChanged && Core::IsAppLaunched()) {
		Core::App().refreshApplicationIcon();
		Core::App().tray().updateIconCounters();
		Core::App().domain().notifyUnreadBadgeChanged();
	}
	repaintApp();
}

rpl::lifetime lifetime; // idk reactivity dies when placed in `GhostModeAccountSettings` as field

} // namespace

GhostModeAccountSettings::GhostModeAccountSettings() {
	rpl::combine(
		_sendReadMessages.value(),
		_sendReadMessagesLocked.value(),
		_sendReadStories.value(),
		_sendReadStoriesLocked.value(),
		_sendOnlinePackets.value(),
		_sendOnlinePacketsLocked.value(),
		_sendUploadProgress.value(),
		_sendUploadProgressLocked.value(),
		_sendOfflinePacketAfterOnline.value(),
		_sendOfflinePacketAfterOnlineLocked.value()
	) | rpl::on_next([=](
			bool readMsg, bool readMsgLocked,
			bool readStories, bool readStoriesLocked,
			bool online, bool onlineLocked,
			bool upload, bool uploadLocked,
			bool offline, bool offlineLocked) {
		_ghostModeActive = (readMsgLocked || !readMsg)
			&& (readStoriesLocked || !readStories)
			&& (onlineLocked || !online)
			&& (uploadLocked || !upload)
			&& (offlineLocked || offline);
	}, lifetime);
}

void GhostModeAccountSettings::applyLaunchGhostOverride() {
	if (_launchGhostOverrideApplied) {
		return;
	}
	_launchGhostOverrideApplied = true;
	_launchGhostPersisted.sendReadMessages = _sendReadMessages.current();
	_launchGhostPersisted.sendReadStories = _sendReadStories.current();
	_launchGhostPersisted.sendOnlinePackets = _sendOnlinePackets.current();
	_launchGhostPersisted.sendUploadProgress = _sendUploadProgress.current();
	_launchGhostPersisted.sendOfflinePacketAfterOnline
		= _sendOfflinePacketAfterOnline.current();
	_sendReadMessages = false;
	_sendReadStories = false;
	_sendOnlinePackets = false;
	_sendUploadProgress = false;
	_sendOfflinePacketAfterOnline = true;
}

void GhostModeAccountSettings::setSendReadMessages(bool val) {
	if (_sendReadMessages.current() == val) return;
	_launchGhostPersisted.sendReadMessages.reset();
	_sendReadMessages = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendReadStories(bool val) {
	if (_sendReadStories.current() == val) return;
	_launchGhostPersisted.sendReadStories.reset();
	_sendReadStories = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendOnlinePackets(bool val) {
	if (_sendOnlinePackets.current() == val) return;
	_launchGhostPersisted.sendOnlinePackets.reset();
	_sendOnlinePackets = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendUploadProgress(bool val) {
	if (_sendUploadProgress.current() == val) return;
	_launchGhostPersisted.sendUploadProgress.reset();
	_sendUploadProgress = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendOfflinePacketAfterOnline(bool val) {
	if (_sendOfflinePacketAfterOnline.current() == val) return;
	_launchGhostPersisted.sendOfflinePacketAfterOnline.reset();
	_sendOfflinePacketAfterOnline = val;
	AyuWorker::scheduleCheck();
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setMarkReadAfterAction(bool val) {
	if (_markReadAfterAction.current() == val) return;
	_markReadAfterAction = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setUseScheduledMessages(bool val) {
	if (_useScheduledMessages.current() == val) return;
	_useScheduledMessages = val;
	AyuSettings::saveDelayed();
}

bool GhostModeAccountSettings::shouldSendWithoutSound() const {
	switch (_sendWithoutSound.current()) {
	case SendWithoutSoundOption::Never:
		return false;
	case SendWithoutSoundOption::InGhostMode:
		return isGhostModeActive();
	case SendWithoutSoundOption::Always:
		return true;
	}
	Unexpected("Value in GhostModeAccountSettings::shouldSendWithoutSound.");
}

void GhostModeAccountSettings::setSendWithoutSound(
		SendWithoutSoundOption val) {
	if (_sendWithoutSound.current() == val) return;
	_sendWithoutSound = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSuggestGhostModeBeforeViewingStory(bool val) {
	if (_suggestGhostModeBeforeViewingStory.current() == val) return;
	_suggestGhostModeBeforeViewingStory = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setGhostModeEnabled(bool val) {
	auto offlineChanged = false;
	if (!_sendReadMessagesLocked.current()) {
		_launchGhostPersisted.sendReadMessages.reset();
		_sendReadMessages = !val;
	}
	if (!_sendReadStoriesLocked.current()) {
		_launchGhostPersisted.sendReadStories.reset();
		_sendReadStories = !val;
	}
	if (!_sendOnlinePacketsLocked.current()) {
		_launchGhostPersisted.sendOnlinePackets.reset();
		_sendOnlinePackets = !val;
	}
	if (!_sendUploadProgressLocked.current()) {
		_launchGhostPersisted.sendUploadProgress.reset();
		_sendUploadProgress = !val;
	}
	if (!_sendOfflinePacketAfterOnlineLocked.current()) {
		_launchGhostPersisted.sendOfflinePacketAfterOnline.reset();
		offlineChanged = (_sendOfflinePacketAfterOnline.current() != val);
		_sendOfflinePacketAfterOnline = val;
	}
	if (offlineChanged) {
		AyuWorker::scheduleCheck();
	}
	AyuSettings::saveDelayed();

	if (val) {
		if (const auto window = Core::App().activeWindow()) {
			if (const auto session = window->maybeSession()) {
				AyuWorker::markAsOnline(session);
			}
		}
	}
}

void GhostModeAccountSettings::setSendReadMessagesLocked(bool val) {
	if (_sendReadMessagesLocked.current() == val) return;
	_sendReadMessagesLocked = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendReadStoriesLocked(bool val) {
	if (_sendReadStoriesLocked.current() == val) return;
	_sendReadStoriesLocked = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendOnlinePacketsLocked(bool val) {
	if (_sendOnlinePacketsLocked.current() == val) return;
	_sendOnlinePacketsLocked = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendUploadProgressLocked(bool val) {
	if (_sendUploadProgressLocked.current() == val) return;
	_sendUploadProgressLocked = val;
	AyuSettings::saveDelayed();
}

void GhostModeAccountSettings::setSendOfflinePacketAfterOnlineLocked(bool val) {
	if (_sendOfflinePacketAfterOnlineLocked.current() == val) return;
	_sendOfflinePacketAfterOnlineLocked = val;
	AyuSettings::saveDelayed();
}

void to_json(nlohmann::json &j, const GhostModeAccountSettings &s) {
	j = nlohmann::json{
		{"sendReadMessages", s._launchGhostPersisted.sendReadMessages.value_or(s._sendReadMessages.current())},
		{"sendReadStories", s._launchGhostPersisted.sendReadStories.value_or(s._sendReadStories.current())},
		{"sendOnlinePackets", s._launchGhostPersisted.sendOnlinePackets.value_or(s._sendOnlinePackets.current())},
		{"sendUploadProgress", s._launchGhostPersisted.sendUploadProgress.value_or(s._sendUploadProgress.current())},
		{"sendOfflinePacketAfterOnline", s._launchGhostPersisted.sendOfflinePacketAfterOnline.value_or(s._sendOfflinePacketAfterOnline.current())},
		{"markReadAfterAction", s._markReadAfterAction.current()},
		{"useScheduledMessages", s._useScheduledMessages.current()},
		{"sendWithoutSound", s._sendWithoutSound.current()},
		{"suggestGhostModeBeforeViewingStory", s._suggestGhostModeBeforeViewingStory.current()},
		{"sendReadMessagesLocked", s._sendReadMessagesLocked.current()},
		{"sendReadStoriesLocked", s._sendReadStoriesLocked.current()},
		{"sendOnlinePacketsLocked", s._sendOnlinePacketsLocked.current()},
		{"sendUploadProgressLocked", s._sendUploadProgressLocked.current()},
		{"sendOfflinePacketAfterOnlineLocked", s._sendOfflinePacketAfterOnlineLocked.current()}
	};
}

void from_json(const nlohmann::json &j, GhostModeAccountSettings &s) {
	s._sendReadMessages = j.value("sendReadMessages", true);
	s._sendReadStories = j.value("sendReadStories", true);
	s._sendOnlinePackets = j.value("sendOnlinePackets", true);
	s._sendUploadProgress = j.value("sendUploadProgress", true);
	s._sendOfflinePacketAfterOnline = j.value("sendOfflinePacketAfterOnline", false);
	s._markReadAfterAction = j.value("markReadAfterAction", true);
	s._useScheduledMessages = j.value("useScheduledMessages", false);
	const auto sendWithoutSound = j.find("sendWithoutSound");
	s._sendWithoutSound = (sendWithoutSound == j.end())
		? SendWithoutSoundOption::Never
		: sendWithoutSound->is_boolean()
		? (sendWithoutSound->get<bool>()
			? SendWithoutSoundOption::Always
			: SendWithoutSoundOption::Never)
		: sendWithoutSound->get<SendWithoutSoundOption>();
	s._suggestGhostModeBeforeViewingStory = j.value("suggestGhostModeBeforeViewingStory", true);
	s._sendReadMessagesLocked = j.value("sendReadMessagesLocked", false);
	s._sendReadStoriesLocked = j.value("sendReadStoriesLocked", false);
	s._sendOnlinePacketsLocked = j.value("sendOnlinePacketsLocked", false);
	s._sendUploadProgressLocked = j.value("sendUploadProgressLocked", false);
	s._sendOfflinePacketAfterOnlineLocked = j.value("sendOfflinePacketAfterOnlineLocked", false);
}

void MessageShotSettings::setShowBackground(bool val) {
	if (_showBackground.current() == val) return;
	_showBackground = val;
	AyuSettings::saveDelayed();
}

void MessageShotSettings::setShowDate(bool val) {
	if (_showDate.current() == val) return;
	_showDate = val;
	AyuSettings::saveDelayed();
}

void MessageShotSettings::setShowReactions(bool val) {
	if (_showReactions.current() == val) return;
	_showReactions = val;
	AyuSettings::saveDelayed();
}

void MessageShotSettings::setShowHeaderDecorations(bool val) {
	if (_showHeaderDecorations.current() == val) return;
	_showHeaderDecorations = val;
	AyuSettings::saveDelayed();
}

void MessageShotSettings::setShowColorfulReplies(bool val) {
	if (_showColorfulReplies.current() == val) return;
	_showColorfulReplies = val;
	AyuSettings::saveDelayed();
}

void MessageShotSettings::setRevealSpoilers(bool val) {
	if (_revealSpoilers.current() == val) return;
	_revealSpoilers = val;
	AyuSettings::saveDelayed();
}

bool MessageShotSettings::isCloudThemeEmpty() const {
	return !_cloudThemeId.current()
		&& !_cloudThemeAccessHash.current()
		&& !_cloudThemeDocumentId.current()
		&& _cloudThemeTitle.current().isEmpty();
}

void MessageShotSettings::clearCloudThemeData() {
	_cloudThemeId = uint64(0);
	_cloudThemeAccessHash = uint64(0);
	_cloudThemeDocumentId = uint64(0);
	_cloudThemeTitle = QString();
	_cloudThemeAccountId = uint64(0);
}

void MessageShotSettings::setEmbeddedTheme(int type, uint32 accentColor) {
	if (_embeddedThemeType.current() == type
		&& _embeddedThemeAccentColor.current() == accentColor
		&& isCloudThemeEmpty()) {
		return;
	}
	_embeddedThemeType = type;
	_embeddedThemeAccentColor = accentColor;
	clearCloudThemeData();
	AyuSettings::saveDelayed();
}

void MessageShotSettings::setCloudTheme(uint64 accountId, uint64 id, uint64 accessHash, uint64 documentId, const QString &title) {
	if (_embeddedThemeType.current() == -1
		&& _embeddedThemeAccentColor.current() == 0
		&& _cloudThemeAccountId.current() == accountId
		&& _cloudThemeId.current() == id
		&& _cloudThemeAccessHash.current() == accessHash
		&& _cloudThemeDocumentId.current() == documentId
		&& _cloudThemeTitle.current() == title) {
		return;
	}
	_embeddedThemeType = -1;
	_embeddedThemeAccentColor = uint32(0);
	_cloudThemeAccountId = accountId;
	_cloudThemeId = id;
	_cloudThemeAccessHash = accessHash;
	_cloudThemeDocumentId = documentId;
	_cloudThemeTitle = title;
	AyuSettings::saveDelayed();
}

void MessageShotSettings::clearTheme() {
	if (_embeddedThemeType.current() == -1
		&& _embeddedThemeAccentColor.current() == 0
		&& isCloudThemeEmpty()) {
		return;
	}
	_embeddedThemeType = -1;
	_embeddedThemeAccentColor = uint32(0);
	clearCloudThemeData();
	AyuSettings::saveDelayed();
}

void to_json(nlohmann::json &j, const MessageShotSettings &s) {
	j = nlohmann::json{
		{"showBackground", s._showBackground.current()},
		{"showDate", s._showDate.current()},
		{"showReactions", s._showReactions.current()},
		{"showHeaderDecorations", s._showHeaderDecorations.current()},
		{"showColorfulReplies", s._showColorfulReplies.current()},
		{"revealSpoilers", s._revealSpoilers.current()},
		{"embeddedThemeType", s._embeddedThemeType.current()},
		{"embeddedThemeAccentColor", s._embeddedThemeAccentColor.current()},
		{"cloudThemeId", s._cloudThemeId.current()},
		{"cloudThemeAccessHash", s._cloudThemeAccessHash.current()},
		{"cloudThemeDocumentId", s._cloudThemeDocumentId.current()},
		{"cloudThemeTitle", s._cloudThemeTitle.current()},
		{"cloudThemeAccountId", s._cloudThemeAccountId.current()},
	};
}

void from_json(const nlohmann::json &j, MessageShotSettings &s) {
	s._showBackground = j.value("showBackground", true);
	s._showDate = j.value("showDate", false);
	s._showReactions = j.value("showReactions", false);
	s._showHeaderDecorations = j.value("showHeaderDecorations", true);
	s._showColorfulReplies = j.value("showColorfulReplies", true);
	s._revealSpoilers = j.value("revealSpoilers", true);
	s._embeddedThemeType = j.value("embeddedThemeType", j.value("themeType", -1));
	s._embeddedThemeAccentColor = j.value("embeddedThemeAccentColor", j.value("themeAccentColor", uint32(0)));
	s._cloudThemeId = j.value("cloudThemeId", uint64(0));
	s._cloudThemeAccessHash = j.value("cloudThemeAccessHash", uint64(0));
	s._cloudThemeDocumentId = j.value("cloudThemeDocumentId", uint64(0));
	s._cloudThemeTitle = j.value("cloudThemeTitle", QString());
	s._cloudThemeAccountId = j.value("cloudThemeAccountId", uint64(0));
}

void to_json(nlohmann::json &j, const LinkPreviewRule &r) {
	j = nlohmann::json{
		{"match", r.match},
		{"replacement", r.replacement},
		{"isRegex", r.isRegex},
		{"enabled", r.enabled},
	};
}

void from_json(const nlohmann::json &j, LinkPreviewRule &r) {
	r.match = j.value("match", QString()).trimmed();
	r.replacement = j.value("replacement", QString()).trimmed();
	r.isRegex = j.value("isRegex", false);
	r.enabled = j.value("enabled", true);
}

std::vector<LinkPreviewRule> AyuSettings::defaultLinkPreviewRules() {
	return {
		{ u"twitter.com"_q, u"fixupx.com"_q, false, true },
		{ u"x.com"_q, u"fixupx.com"_q, false, true },
		{ u"tiktok.com"_q, u"kktiktok.com"_q, false, true },
		{ u"reddit.com"_q, u"vxreddit.com"_q, false, true },
		{ u"instagram.com"_q, u"kkclip.com"_q, false, true },
		{ u"pixiv.net"_q, u"phixiv.net"_q, false, true },
	};
}

AyuSettings::AyuSettings()
: _appIcon(AyuAssets::DEFAULT_ICON)
, _editedMark(Core::IsAppLaunched() ? tr::lng_edited(tr::now) : QString("edited"))
, _linkPreviewRules(defaultLinkPreviewRules()) {
}

void AyuSettings::applyFrom(const AyuSettings &other) {
	_saveDeletedMessages = other._saveDeletedMessages.current();
	_saveMessagesHistory = other._saveMessagesHistory.current();
	_saveForBots = other._saveForBots.current();
	_shadowBanIds = other._shadowBanIds;
	_filtersEnabled = other._filtersEnabled.current();
	_filtersEnabledInChats = other._filtersEnabledInChats.current();
	_hideFromBlocked = other._hideFromBlocked.current();
	_semiTransparentDeletedMessages = other._semiTransparentDeletedMessages.current();
	_disableAds = other._disableAds.current();
	_disableStories = other._disableStories.current();
	_disableCustomBackgrounds = other._disableCustomBackgrounds.current();
	_showOnlyAddedEmojisAndStickers = other._showOnlyAddedEmojisAndStickers.current();
	_collapseSimilarChannels = other._collapseSimilarChannels.current();
	_hideSimilarChannels = other._hideSimilarChannels.current();
	_messageBubbleRadius = other._messageBubbleRadius.current();
	_disableOpenLinkWarning = other._disableOpenLinkWarning.current();
	_wideMultiplier = other._wideMultiplier.current();
	_spoofWebviewAsAndroid = other._spoofWebviewAsAndroid.current();
	_increaseWebviewHeight = other._increaseWebviewHeight.current();
	_increaseWebviewWidth = other._increaseWebviewWidth.current();
	_materialSwitches = other._materialSwitches.current();
	_removeMessageTail = other._removeMessageTail.current();
	_disableNotificationsDelay = other._disableNotificationsDelay.current();
	_localPremium = other._localPremium.current();
	_showChannelReactions = other._showChannelReactions.current();
	_showGroupReactions = other._showGroupReactions.current();
	_showPrivateChatReactions = other._showPrivateChatReactions.current();
	_appIcon = other._appIcon.current();
	_simpleQuotesAndReplies = other._simpleQuotesAndReplies.current();
	_hideFastShare = other._hideFastShare.current();
	_replaceBottomInfoWithIcons = other._replaceBottomInfoWithIcons.current();
	_deletedMark = other._deletedMark.current();
	_editedMark = other._editedMark.current();
	_unlimitedRecentStickers = other._unlimitedRecentStickers.current();
	_showReactionsPanelInContextMenu = other._showReactionsPanelInContextMenu.current();
	_showViewsPanelInContextMenu = other._showViewsPanelInContextMenu.current();
	_showHideMessageInContextMenu = other._showHideMessageInContextMenu.current();
	_showUserMessagesInContextMenu = other._showUserMessagesInContextMenu.current();
	_showMessageDetailsInContextMenu = other._showMessageDetailsInContextMenu.current();
	_showRepeatMessageInContextMenu = other._showRepeatMessageInContextMenu.current();
	_showAddFilterInContextMenu = other._showAddFilterInContextMenu.current();
	_showAttachButtonInMessageField = other._showAttachButtonInMessageField.current();
	_showCommandsButtonInMessageField = other._showCommandsButtonInMessageField.current();
	_showEmojiButtonInMessageField = other._showEmojiButtonInMessageField.current();
	_showMicrophoneButtonInMessageField = other._showMicrophoneButtonInMessageField.current();
	_showAutoDeleteButtonInMessageField = other._showAutoDeleteButtonInMessageField.current();
	_showGiftButtonInMessageField = other._showGiftButtonInMessageField.current();
	_showAiEditorButtonInMessageField = other._showAiEditorButtonInMessageField.current();
	_showAttachPopup = other._showAttachPopup.current();
	_showEmojiPopup = other._showEmojiPopup.current();
	_showMyProfileInDrawer = other._showMyProfileInDrawer.current();
	_showBotsInDrawer = other._showBotsInDrawer.current();
	_showNewGroupInDrawer = other._showNewGroupInDrawer.current();
	_showNewChannelInDrawer = other._showNewChannelInDrawer.current();
	_showContactsInDrawer = other._showContactsInDrawer.current();
	_showCallsInDrawer = other._showCallsInDrawer.current();
	_showSavedMessagesInDrawer = other._showSavedMessagesInDrawer.current();
	_showLReadToggleInDrawer = other._showLReadToggleInDrawer.current();
	_showSReadToggleInDrawer = other._showSReadToggleInDrawer.current();
	_showNightModeToggleInDrawer = other._showNightModeToggleInDrawer.current();
	_showGhostToggleInDrawer = other._showGhostToggleInDrawer.current();
	_showStreamerToggleInDrawer = other._showStreamerToggleInDrawer.current();
	_showGhostToggleInTray = other._showGhostToggleInTray.current();
	_showStreamerToggleInTray = other._showStreamerToggleInTray.current();
	_hidePremiumStatuses = other._hidePremiumStatuses.current();
	_monoFont = other._monoFont.current();
	_hideNotificationCounters = other._hideNotificationCounters.current();
	_hideNotificationBadge = other._hideNotificationBadge.current();
	_hideAllChatsFolder = other._hideAllChatsFolder.current();
	_channelBottomButton = other._channelBottomButton.current();
	_quickAdminShortcuts = other._quickAdminShortcuts.current();
	_disableGreetingSticker = other._disableGreetingSticker.current();
	_showPeerId = other._showPeerId.current();
	_showMessageSeconds = other._showMessageSeconds.current();
	_showMessageShot = other._showMessageShot.current();
	_filterZalgo = other._filterZalgo.current();
	_stickerConfirmation = other._stickerConfirmation.current();
	_gifConfirmation = other._gifConfirmation.current();
	_voiceConfirmation = other._voiceConfirmation.current();
	_roundConfirmation = other._roundConfirmation.current();
	_translationProvider = other._translationProvider.current();
	_adaptiveCoverColor = other._adaptiveCoverColor.current();
	_improveLinkPreviews = other._improveLinkPreviews.current();
	_crashReporting = other._crashReporting.current();
	_avatarCorners = other._avatarCorners.current();
	_singleCornerRadius = other._singleCornerRadius.current();
	_streamerMode = other._streamerMode.current();
	_keepOriginalAfterTranslation = other._keepOriginalAfterTranslation.current();
	_deepLMode = other._deepLMode.current();
	_deepLFormality = other._deepLFormality.current();
	_deepLxCustomApi = other._deepLxCustomApi.current();
	_llmApiFormat = other._llmApiFormat.current();
	_llmApiUrl = other._llmApiUrl.current();
	_llmModel = other._llmModel.current();
	_llmSystemPrompt = other._llmSystemPrompt.current();
	_llmTemperature = other._llmTemperature.current();
	_llmUseContext = other._llmUseContext.current();
	_hideRepliesToBlocked = other._hideRepliesToBlocked.current();
	_showForwardedOriginalDate = other._showForwardedOriginalDate.current();
	_showPollVoteCountBeforeVote = other._showPollVoteCountBeforeVote.current();
	_blockDangerousAutoDownload = other._blockDangerousAutoDownload.current();
	_showReminderInContextMenu = other._showReminderInContextMenu.current();
	_showDeleteDownloadedInContextMenu = other._showDeleteDownloadedInContextMenu.current();
	_quickAdminOnAvatarRightClick = other._quickAdminOnAvatarRightClick.current();
	_stripUrlTrackingParams = other._stripUrlTrackingParams.current();
	_linkPreviewRules = other._linkPreviewRules;
	_useGlobalGhostMode = other._useGlobalGhostMode.current();

	const auto defaultGhost = json(GhostModeAccountSettings());
	for (auto &[accountId, dstPtr] : _ghostAccounts) {
		auto &dst = *dstPtr;
		dst._launchGhostOverrideApplied = false;
		dst._launchGhostPersisted = {};
		const auto it = other._ghostAccounts.find(accountId);
		if (it != other._ghostAccounts.end()) {
			from_json(json(*it->second), dst);
		} else {
			from_json(defaultGhost, dst);
		}
		if (cGhost()) {
			dst.applyLaunchGhostOverride();
		}
	}
	for (const auto &[accountId, src] : other._ghostAccounts) {
		if (_ghostAccounts.contains(accountId)) {
			continue;
		}
		auto account = std::make_unique<GhostModeAccountSettings>();
		auto &dst = *account;
		from_json(json(*src), dst);
		if (cGhost()) {
			dst.applyLaunchGhostOverride();
		}
		_ghostAccounts.emplace(accountId, std::move(account));
	}

	from_json(json(other._messageShotSettings), _messageShotSettings);
}

AyuSettings &AyuSettings::getInstance() {
	static AyuSettings instance;
	return instance;
}

void AyuSettings::load() {
	settingsLoaded = true;
	auto &settings = getInstance();
	auto migrated = false;
	auto parsedOk = false;

	QFile file(getSettingsPath());
	if (file.open(QIODevice::ReadOnly)) {
		try {
			const auto raw = file.readAll();
			file.close();
			auto p = json::parse(raw.begin(), raw.end());

			if (!p.contains("ghostModeSettings")) {
				p["ghostModeSettings"] = nlohmann::json::object({
					{"0", {
						{"sendReadMessages", p.value("sendReadMessages", true)},
						{"sendReadStories", p.value("sendReadStories", true)},
						{"sendOnlinePackets", p.value("sendOnlinePackets", true)},
						{"sendUploadProgress", p.value("sendUploadProgress", true)},
						{"sendOfflinePacketAfterOnline", p.value("sendOfflinePacketAfterOnline", false)},
						{"markReadAfterAction", p.value("markReadAfterAction", true)},
						{"useScheduledMessages", p.value("useScheduledMessages", false)},
						{"sendWithoutSound", p.value("sendWithoutSound", false)}
					}}
				});
				p["useGlobalGhostMode"] = true;
				migrated = true;

				LOG(("AyuGramSettings: migrated ghost mode settings to per-account format"));
			}

			try {
				AyuSettings parsed;
				from_json(p, parsed);
				settings = std::move(parsed);
				parsedOk = true;
			} catch (...) {
				LOG(("AyuGramSettings: failed to parse settings file"));
			}
		} catch (...) {
			LOG(("AyuGramSettings: failed to read settings file (not json-like)"));
		}
	}

	if (parsedOk) {
		settings.validate();
		if (migrated) {
			saveDelayed();
		}
	}
}

void AyuSettings::ensureLoaded() {
	if (!settingsLoaded) {
		load();
	}
}

void AyuSettings::save() {
	if (saveTimer) {
		saveTimer->cancel();
	}

	auto &settings = getInstance();
	const auto data = json(settings).dump(4);

	const auto path = getSettingsPath();
	QDir().mkpath(QFileInfo(path).absolutePath());

	QSaveFile file(path);
	if (file.open(QIODevice::WriteOnly)) {
		const auto written = file.write(data.data(), qint64(data.size()));
		if (written == qint64(data.size()) && file.commit()) {
			settingsDirty = false;
			return;
		}
	}

	settingsDirty = true;
	LOG(("AyuGramSettings: failed to save settings file"));
}

void AyuSettings::saveDelayed() {
	settingsDirty = true;
	if (Core::Quitting() || !QCoreApplication::instance()) {
		save();
		return;
	}
	if (!saveTimer) {
		saveTimer = std::make_unique<base::Timer>([] {
			saveIfDirty();
		});
	}
	saveTimer->callOnce(kSaveSettingsDelay);
}

void AyuSettings::saveIfDirty() {
	if (saveTimer) {
		saveTimer->cancel();
	}
	if (settingsDirty) {
		save();
	}
}

void AyuSettings::finish() {
	saveIfDirty();
	saveTimer.reset();
	settingsLoaded = false;
}

void AyuSettings::reset() {
	auto &settings = getInstance();
	AyuSettings defaults;
	const auto badgeChanged = (settings.hideNotificationBadge()
		!= defaults.hideNotificationBadge());
	settings.applyFrom(defaults);
	save();
	applyRuntimeSideEffects(settings, badgeChanged);
}

QByteArray AyuSettings::exportDiffJson() {
	ensureLoaded();
	const auto current = json(getInstance());
	const auto defaults = json(AyuSettings());
	const auto defaultGhost = json(GhostModeAccountSettings());

	auto diff = json::object();
	for (const auto &[key, value] : current.items()) {
		if (key == "ghostModeSettings" && value.is_object()) {
			auto ghostDiff = json::object();
			for (const auto &[accountKey, accountVal] : value.items()) {
				if (accountVal != defaultGhost) {
					ghostDiff[accountKey] = accountVal;
				}
			}
			if (!ghostDiff.empty()) {
				diff[key] = std::move(ghostDiff);
			}
		} else if (!defaults.contains(key) || defaults.at(key) != value) {
			diff[key] = value;
		}
	}
	stripForbiddenSecretKeys(diff);

	const auto envelope = json{
		{"schemaVersion", kExportSchemaVersion},
		{"settings", std::move(diff)},
	};
	return QByteArray::fromStdString(envelope.dump(4));
}

ImportSettingsResult AyuSettings::importJson(const QByteArray &data) {
	ensureLoaded();
	if (data.size() > kMaxImportSettingsBytes) {
		return { false, false, u"File exceeds 5 MiB limit"_q };
	}
	try {
		const auto root = json::parse(data.begin(), data.end());
		if (!root.is_object()) {
			return { false, false, u"Invalid JSON object"_q };
		}

		auto payload = root;
		if (root.contains("settings")) {
			if (!root.at("settings").is_object()) {
				return { false, false, u"Invalid settings payload"_q };
			}
			if (root.contains("schemaVersion")) {
				if (!root.at("schemaVersion").is_number_integer()) {
					return { false, false, u"Invalid schemaVersion"_q };
				}
				const auto version = root.at("schemaVersion").get<int>();
				if (version < 1 || version > kExportSchemaVersion) {
					return {
						false,
						false,
						u"Unsupported schemaVersion: %1"_q.arg(version),
					};
				}
			}
			payload = root.at("settings");
		}
		stripForbiddenSecretKeys(payload);

		AyuSettings imported;
		from_json(payload, imported);
		imported.validateValues();

		auto &current = getInstance();
		const auto badgeChanged = (current.hideNotificationBadge()
			!= imported.hideNotificationBadge());
		const auto restartRequired =
			(current.disableStories() != imported.disableStories())
			|| (current.filterZalgo() != imported.filterZalgo())
			|| (current.avatarCorners() != imported.avatarCorners())
			|| (current.messageBubbleRadius() != imported.messageBubbleRadius())
			|| (current.wideMultiplier() != imported.wideMultiplier())
			|| (current.monoFont() != imported.monoFont());

		current.applyFrom(imported);
		save();
		applyRuntimeSideEffects(current, badgeChanged);

		return { true, restartRequired, QString() };
	} catch (const std::exception &ex) {
		return { false, false, QString::fromUtf8(ex.what()) };
	} catch (...) {
		return { false, false, u"Unknown parse error"_q };
	}
}

GhostModeAccountSettings &AyuSettings::ghost(not_null<Main::Session*> session) {
	return ghost(session->userId().bare);
}

GhostModeAccountSettings &AyuSettings::ghost(uint64 userId) {
	auto &settings = getInstance();
	auto overriddenId = settings.getOverriddenGhostUserId(userId);

	auto it = settings._ghostAccounts.find(overriddenId);
	if (it == settings._ghostAccounts.end()) {
		auto account = std::make_unique<GhostModeAccountSettings>();
		it = settings._ghostAccounts.emplace(overriddenId, std::move(account)).first;
	}
	if (cGhost()) {
		it->second->applyLaunchGhostOverride();
	}

	return *it->second;
}

GhostModeAccountSettings &AyuSettings::ghost() {
	if (const auto window = Core::App().activeWindow()) {
		if (const auto session = window->maybeSession()) {
			return ghost(session);
		}
	}
	return ghost(0);
}

void AyuSettings::setUseGlobalGhostMode(bool val) {
	if (_useGlobalGhostMode.current() == val) return;
	_useGlobalGhostMode = val;
	AyuWorker::scheduleCheck();
	saveDelayed();
}

void AyuSettings::addShadowBan(int64 id) {
	if (_shadowBanIds.insert(id).second) {
		FiltersCacheController::invalidateBlockedMessages();
		FiltersCacheController::fireUpdate();
		saveDelayed();
	}
}

void AyuSettings::removeShadowBan(int64 id) {
	if (_shadowBanIds.erase(id) > 0) {
		FiltersCacheController::invalidateBlockedMessages();
		FiltersCacheController::fireUpdate();
		saveDelayed();
	}
}

bool AyuSettings::validateValues() {
	AyuSettings defaults;
	auto modified = false;

	auto validateRange = [&](auto &var, auto min, auto max, const auto &defaultVar) {
		const auto val = var.current();
		if (!(val >= min && val <= max)) {
			var = defaultVar.current();
			modified = true;
		}
	};

	auto validateEnum = [&](auto &var, const auto &defaultVar, int max = 2) {
		auto intVal = static_cast<int>(var.current());
		if (intVal < 0 || intVal > max) {
			var = defaultVar.current();
			modified = true;
		}
	};

	validateEnum(_showPeerId, defaults._showPeerId);
	validateEnum(_channelBottomButton, defaults._channelBottomButton);
	validateEnum(_showReactionsPanelInContextMenu, defaults._showReactionsPanelInContextMenu);
	validateEnum(_showViewsPanelInContextMenu, defaults._showViewsPanelInContextMenu);
	validateEnum(_showHideMessageInContextMenu, defaults._showHideMessageInContextMenu);
	validateEnum(_showUserMessagesInContextMenu, defaults._showUserMessagesInContextMenu);
	validateEnum(_showMessageDetailsInContextMenu, defaults._showMessageDetailsInContextMenu);
	validateEnum(_showRepeatMessageInContextMenu, defaults._showRepeatMessageInContextMenu);
	validateEnum(_showAddFilterInContextMenu, defaults._showAddFilterInContextMenu);
	validateEnum(_showReminderInContextMenu, defaults._showReminderInContextMenu);
	validateEnum(_showDeleteDownloadedInContextMenu, defaults._showDeleteDownloadedInContextMenu);

	validateEnum(_translationProvider, defaults._translationProvider, 5);
	validateEnum(_deepLMode, defaults._deepLMode, 2);
	validateEnum(_deepLFormality, defaults._deepLFormality, 2);
	validateEnum(_llmApiFormat, defaults._llmApiFormat, 3);
	validateRange(_llmTemperature, 0.0, 2.0, defaults._llmTemperature);
	if ((_translationProvider.current() == TranslationProvider::Native)
		&& !Platform::IsTranslateProviderAvailable()) {
		_translationProvider = defaults._translationProvider.current();
		modified = true;
	}

	const auto prevRulesSize = _linkPreviewRules.size();
	std::erase_if(_linkPreviewRules, [](const LinkPreviewRule &rule) {
		return rule.match.trimmed().isEmpty()
			|| rule.replacement.trimmed().isEmpty();
	});
	if (_linkPreviewRules.size() != prevRulesSize) {
		modified = true;
	}

	validateRange(_messageBubbleRadius, 0, 16, defaults._messageBubbleRadius);
	validateRange(_wideMultiplier, 0.5, 4.0, defaults._wideMultiplier);
	validateRange(_avatarCorners, 0, AyuUiSettings::kMaxAvatarCorners, defaults._avatarCorners);

	const auto embeddedType = _messageShotSettings._embeddedThemeType.current();
	auto embeddedTypeValid = (embeddedType == -1) || (embeddedType >= 0 && embeddedType <= 3); // from Window::Theme::EmbeddedType::DayBlue to Window::Theme::EmbeddedType::NightGreen
	if (!embeddedTypeValid) {
		_messageShotSettings._embeddedThemeType = defaults._messageShotSettings._embeddedThemeType.current();
		_messageShotSettings._embeddedThemeAccentColor = defaults._messageShotSettings._embeddedThemeAccentColor.current();
		modified = true;
	}

	return modified;
}

void AyuSettings::validate() {
	if (validateValues()) {
		saveDelayed();
	}
}

void AyuSettings::setSaveDeletedMessages(bool val) {
	if (_saveDeletedMessages.current() == val) return;
	_saveDeletedMessages = val;
	saveDelayed();
}

void AyuSettings::setSaveMessagesHistory(bool val) {
	if (_saveMessagesHistory.current() == val) return;
	_saveMessagesHistory = val;
	saveDelayed();
}

void AyuSettings::setSaveForBots(bool val) {
	if (_saveForBots.current() == val) return;
	_saveForBots = val;
	saveDelayed();
}

void AyuSettings::setFiltersEnabled(bool val) {
	if (_filtersEnabled.current() == val) return;
	_filtersEnabled = val;
	saveDelayed();
}

void AyuSettings::setFiltersEnabledInChats(bool val) {
	if (_filtersEnabledInChats.current() == val) return;
	_filtersEnabledInChats = val;
	saveDelayed();
}

void AyuSettings::setHideFromBlocked(bool val) {
	if (_hideFromBlocked.current() == val) return;
	_hideFromBlocked = val;
	saveDelayed();
}

void AyuSettings::setSemiTransparentDeletedMessages(bool val) {
	if (_semiTransparentDeletedMessages.current() == val) return;
	_semiTransparentDeletedMessages = val;
	saveDelayed();
}

void AyuSettings::setDisableAds(bool val) {
	if (_disableAds.current() == val) return;
	_disableAds = val;
	saveDelayed();
}

void AyuSettings::setDisableStories(bool val) {
	if (_disableStories.current() == val) return;
	_disableStories = val;
	saveDelayed();
}

void AyuSettings::setDisableCustomBackgrounds(bool val) {
	if (_disableCustomBackgrounds.current() == val) return;
	_disableCustomBackgrounds = val;
	saveDelayed();
}

void AyuSettings::setHidePremiumStatuses(bool val) {
	if (_hidePremiumStatuses.current() == val) return;
	_hidePremiumStatuses = val;
	saveDelayed();
}

void AyuSettings::setShowOnlyAddedEmojisAndStickers(bool val) {
	if (_showOnlyAddedEmojisAndStickers.current() == val) return;
	_showOnlyAddedEmojisAndStickers = val;
	saveDelayed();
}

void AyuSettings::setCollapseSimilarChannels(bool val) {
	if (_collapseSimilarChannels.current() == val) return;
	_collapseSimilarChannels = val;
	saveDelayed();
}

void AyuSettings::setHideSimilarChannels(bool val) {
	if (_hideSimilarChannels.current() == val) return;
	_hideSimilarChannels = val;
	saveDelayed();
}

void AyuSettings::setMessageBubbleRadius(int val) {
	if (_messageBubbleRadius.current() == val) return;
	_messageBubbleRadius = val;
	saveDelayed();
}

void AyuSettings::setWideMultiplier(double val) {
	if (_wideMultiplier.current() == val) return;
	_wideMultiplier = val;
	// doesn't work because it should be set before style::StartManager()
	// AyuUiSettings::setWideMultiplier(val);
	// repaintApp();
	saveDelayed();
}

void AyuSettings::setSpoofWebviewAsAndroid(bool val) {
	if (_spoofWebviewAsAndroid.current() == val) return;
	_spoofWebviewAsAndroid = val;
	saveDelayed();
}

void AyuSettings::setDisableOpenLinkWarning(bool val) {
	if (_disableOpenLinkWarning.current() == val) return;
	_disableOpenLinkWarning = val;
	saveDelayed();
}

void AyuSettings::setIncreaseWebviewHeight(bool val) {
	if (_increaseWebviewHeight.current() == val) return;
	_increaseWebviewHeight = val;
	saveDelayed();
}

void AyuSettings::setIncreaseWebviewWidth(bool val) {
	if (_increaseWebviewWidth.current() == val) return;
	_increaseWebviewWidth = val;
	saveDelayed();
}

void AyuSettings::setMaterialSwitches(bool val) {
	if (_materialSwitches.current() == val) return;
	_materialSwitches = val;
	AyuUiSettings::setMaterialSwitches(val);
	repaintApp();
	saveDelayed();
}

void AyuSettings::setRemoveMessageTail(bool val) {
	if (_removeMessageTail.current() == val) return;
	_removeMessageTail = val;
	saveDelayed();
}

void AyuSettings::setDisableNotificationsDelay(bool val) {
	if (_disableNotificationsDelay.current() == val) return;
	_disableNotificationsDelay = val;
	saveDelayed();
}

void AyuSettings::setLocalPremium(bool val) {
	if (_localPremium.current() == val) return;
	_localPremium = val;
	saveDelayed();
}

void AyuSettings::setShowChannelReactions(bool val) {
	if (_showChannelReactions.current() == val) return;
	_showChannelReactions = val;
	saveDelayed();
}

void AyuSettings::setShowGroupReactions(bool val) {
	if (_showGroupReactions.current() == val) return;
	_showGroupReactions = val;
	saveDelayed();
}

void AyuSettings::setShowPrivateChatReactions(bool val) {
	if (_showPrivateChatReactions.current() == val) return;
	_showPrivateChatReactions = val;
	saveDelayed();
}

void AyuSettings::setAppIcon(const QString &val) {
	if (_appIcon.current() == val) return;
	_appIcon = val;
	saveDelayed();
}

void AyuSettings::setSimpleQuotesAndReplies(bool val) {
	if (_simpleQuotesAndReplies.current() == val) return;
	_simpleQuotesAndReplies = val;
	saveDelayed();
}

void AyuSettings::setHideFastShare(bool val) {
	if (_hideFastShare.current() == val) return;
	_hideFastShare = val;
	saveDelayed();
}

void AyuSettings::setReplaceBottomInfoWithIcons(bool val) {
	if (_replaceBottomInfoWithIcons.current() == val) return;
	_replaceBottomInfoWithIcons = val;
	saveDelayed();
}

void AyuSettings::setDeletedMark(const QString &val) {
	if (_deletedMark.current() == val) return;
	_deletedMark = val;
	saveDelayed();
}

void AyuSettings::setEditedMark(const QString &val) {
	if (_editedMark.current() == val) return;
	_editedMark = val;
	saveDelayed();
}

void AyuSettings::setUnlimitedRecentStickers(bool val) {
	if (_unlimitedRecentStickers.current() == val) return;
	_unlimitedRecentStickers = val;
	saveDelayed();
}

void AyuSettings::setShowReactionsPanelInContextMenu(ContextMenuVisibility val) {
	if (_showReactionsPanelInContextMenu.current() == val) return;
	_showReactionsPanelInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowViewsPanelInContextMenu(ContextMenuVisibility val) {
	if (_showViewsPanelInContextMenu.current() == val) return;
	_showViewsPanelInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowHideMessageInContextMenu(ContextMenuVisibility val) {
	if (_showHideMessageInContextMenu.current() == val) return;
	_showHideMessageInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowUserMessagesInContextMenu(ContextMenuVisibility val) {
	if (_showUserMessagesInContextMenu.current() == val) return;
	_showUserMessagesInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowMessageDetailsInContextMenu(ContextMenuVisibility val) {
	if (_showMessageDetailsInContextMenu.current() == val) return;
	_showMessageDetailsInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowRepeatMessageInContextMenu(ContextMenuVisibility val) {
	if (_showRepeatMessageInContextMenu.current() == val) return;
	_showRepeatMessageInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowAddFilterInContextMenu(ContextMenuVisibility val) {
	if (_showAddFilterInContextMenu.current() == val) return;
	_showAddFilterInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowAttachButtonInMessageField(bool val) {
	if (_showAttachButtonInMessageField.current() == val) return;
	_showAttachButtonInMessageField = val;
	saveDelayed();
}

void AyuSettings::setShowCommandsButtonInMessageField(bool val) {
	if (_showCommandsButtonInMessageField.current() == val) return;
	_showCommandsButtonInMessageField = val;
	saveDelayed();
}

void AyuSettings::setShowEmojiButtonInMessageField(bool val) {
	if (_showEmojiButtonInMessageField.current() == val) return;
	_showEmojiButtonInMessageField = val;
	saveDelayed();
}

void AyuSettings::setShowMicrophoneButtonInMessageField(bool val) {
	if (_showMicrophoneButtonInMessageField.current() == val) return;
	_showMicrophoneButtonInMessageField = val;
	saveDelayed();
}

void AyuSettings::setShowAutoDeleteButtonInMessageField(bool val) {
	if (_showAutoDeleteButtonInMessageField.current() == val) return;
	_showAutoDeleteButtonInMessageField = val;
	saveDelayed();
}

void AyuSettings::setShowGiftButtonInMessageField(bool val) {
	if (_showGiftButtonInMessageField.current() == val) return;
	_showGiftButtonInMessageField = val;
	saveDelayed();
}

void AyuSettings::setShowAiEditorButtonInMessageField(bool val) {
	if (_showAiEditorButtonInMessageField.current() == val) return;
	_showAiEditorButtonInMessageField = val;
	saveDelayed();
}

void AyuSettings::setShowAttachPopup(bool val) {
	if (_showAttachPopup.current() == val) return;
	_showAttachPopup = val;
	saveDelayed();
}

void AyuSettings::setShowEmojiPopup(bool val) {
	if (_showEmojiPopup.current() == val) return;
	_showEmojiPopup = val;
	saveDelayed();
}

void AyuSettings::setShowMyProfileInDrawer(bool val) {
	if (_showMyProfileInDrawer.current() == val) return;
	_showMyProfileInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowBotsInDrawer(bool val) {
	if (_showBotsInDrawer.current() == val) return;
	_showBotsInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowNewGroupInDrawer(bool val) {
	if (_showNewGroupInDrawer.current() == val) return;
	_showNewGroupInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowNewChannelInDrawer(bool val) {
	if (_showNewChannelInDrawer.current() == val) return;
	_showNewChannelInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowContactsInDrawer(bool val) {
	if (_showContactsInDrawer.current() == val) return;
	_showContactsInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowCallsInDrawer(bool val) {
	if (_showCallsInDrawer.current() == val) return;
	_showCallsInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowSavedMessagesInDrawer(bool val) {
	if (_showSavedMessagesInDrawer.current() == val) return;
	_showSavedMessagesInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowLReadToggleInDrawer(bool val) {
	if (_showLReadToggleInDrawer.current() == val) return;
	_showLReadToggleInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowSReadToggleInDrawer(bool val) {
	if (_showSReadToggleInDrawer.current() == val) return;
	_showSReadToggleInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowNightModeToggleInDrawer(bool val) {
	if (_showNightModeToggleInDrawer.current() == val) return;
	_showNightModeToggleInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowGhostToggleInDrawer(bool val) {
	if (_showGhostToggleInDrawer.current() == val) return;
	_showGhostToggleInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowStreamerToggleInDrawer(bool val) {
	if (_showStreamerToggleInDrawer.current() == val) return;
	_showStreamerToggleInDrawer = val;
	saveDelayed();
}

void AyuSettings::setShowGhostToggleInTray(bool val) {
	if (_showGhostToggleInTray.current() == val) return;
	_showGhostToggleInTray = val;
	saveDelayed();
}

void AyuSettings::setShowStreamerToggleInTray(bool val) {
	if (_showStreamerToggleInTray.current() == val) return;
	_showStreamerToggleInTray = val;
	saveDelayed();
}

void AyuSettings::setMonoFont(const QString &val) {
	if (_monoFont.current() == val) return;
	_monoFont = val;
	// doesn't work because `static const auto family = ...`
	// AyuUiSettings::setMonoFont(val);
	// repaintApp();
	saveDelayed();
}

void AyuSettings::setHideNotificationCounters(bool val) {
	if (_hideNotificationCounters.current() == val) return;
	_hideNotificationCounters = val;
	saveDelayed();
}

void AyuSettings::setHideNotificationBadge(bool val) {
	if (_hideNotificationBadge.current() == val) return;
	_hideNotificationBadge = val;
	Core::App().refreshApplicationIcon();
	Core::App().tray().updateIconCounters();
	Core::App().domain().notifyUnreadBadgeChanged();
	saveDelayed();
}

void AyuSettings::setHideAllChatsFolder(bool val) {
	if (_hideAllChatsFolder.current() == val) return;
	_hideAllChatsFolder = val;
	saveDelayed();
}

void AyuSettings::setChannelBottomButton(ChannelBottomButton val) {
	if (_channelBottomButton.current() == val) return;
	_channelBottomButton = val;
	saveDelayed();
}

void AyuSettings::setQuickAdminShortcuts(bool val) {
	if (_quickAdminShortcuts.current() == val) return;
	_quickAdminShortcuts = val;
	saveDelayed();
}

void AyuSettings::setDisableGreetingSticker(bool val) {
	if (_disableGreetingSticker.current() == val) return;
	_disableGreetingSticker = val;
	saveDelayed();
}

void AyuSettings::setShowPeerId(PeerIdDisplay val) {
	if (_showPeerId.current() == val) return;
	_showPeerId = val;
	saveDelayed();
}

void AyuSettings::setShowMessageSeconds(bool val) {
	if (_showMessageSeconds.current() == val) return;
	_showMessageSeconds = val;
	saveDelayed();
}

void AyuSettings::setShowMessageShot(bool val) {
	if (_showMessageShot.current() == val) return;
	_showMessageShot = val;
	saveDelayed();
}

void AyuSettings::setFilterZalgo(bool val) {
	if (_filterZalgo.current() == val) return;
	_filterZalgo = val;
	saveDelayed();
}

void AyuSettings::setStickerConfirmation(bool val) {
	if (_stickerConfirmation.current() == val) return;
	_stickerConfirmation = val;
	saveDelayed();
}

void AyuSettings::setGifConfirmation(bool val) {
	if (_gifConfirmation.current() == val) return;
	_gifConfirmation = val;
	saveDelayed();
}

void AyuSettings::setVoiceConfirmation(bool val) {
	if (_voiceConfirmation.current() == val) return;
	_voiceConfirmation = val;
	saveDelayed();
}

void AyuSettings::setRoundConfirmation(bool val) {
	if (_roundConfirmation.current() == val) return;
	_roundConfirmation = val;
	saveDelayed();
}

void AyuSettings::setTranslationProvider(TranslationProvider val) {
	if ((val == TranslationProvider::Native)
		&& !Platform::IsTranslateProviderAvailable()) {
		val = TranslationProvider::Telegram;
	}
	if (_translationProvider.current() == val) return;
	_translationProvider = val;
	if (const auto manager = Ayu::Translator::TranslateManager::currentInstance()) {
		manager->resetCache();
	}
	saveDelayed();
}

void AyuSettings::setAdaptiveCoverColor(bool val) {
	if (_adaptiveCoverColor.current() == val) return;
	_adaptiveCoverColor = val;
	saveDelayed();
}

void AyuSettings::setImproveLinkPreviews(bool val) {
	if (_improveLinkPreviews.current() == val) return;
	_improveLinkPreviews = val;
	saveDelayed();
}

void AyuSettings::setCrashReporting(bool val) {
	if (_crashReporting.current() == val) return;
	_crashReporting = val;
	saveDelayed();
}

void AyuSettings::setAvatarCorners(int val) {
	if (_avatarCorners.current() == val) return;
	_avatarCorners = val;
	AyuUiSettings::setAvatarCorners(val);
	saveDelayed();
}

void AyuSettings::setSingleCornerRadius(bool val) {
	if (_singleCornerRadius.current() == val) return;
	_singleCornerRadius = val;
	repaintApp();
	saveDelayed();
}

void AyuSettings::setStreamerMode(bool val) {
	if (_streamerMode.current() == val) return;
	_streamerMode = val;
	AyuFeatures::StreamerMode::apply(val);
	saveDelayed();
}

void AyuSettings::setKeepOriginalAfterTranslation(bool val) {
	if (_keepOriginalAfterTranslation.current() == val) return;
	_keepOriginalAfterTranslation = val;
	repaintApp();
	saveDelayed();
}

void AyuSettings::setDeepLMode(DeepLMode val) {
	if (_deepLMode.current() == val) return;
	_deepLMode = val;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setDeepLFormality(DeepLFormality val) {
	if (_deepLFormality.current() == val) return;
	_deepLFormality = val;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setDeepLxCustomApi(const QString &val) {
	const auto trimmed = val.trimmed();
	if (_deepLxCustomApi.current() == trimmed) return;
	_deepLxCustomApi = trimmed;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setLlmApiFormat(LlmApiFormat val) {
	if (_llmApiFormat.current() == val) return;
	_llmApiFormat = val;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setLlmApiUrl(const QString &val) {
	const auto trimmed = val.trimmed();
	if (_llmApiUrl.current() == trimmed) return;
	_llmApiUrl = trimmed;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setLlmModel(const QString &val) {
	const auto trimmed = val.trimmed();
	if (_llmModel.current() == trimmed) return;
	_llmModel = trimmed;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setLlmSystemPrompt(const QString &val) {
	if (_llmSystemPrompt.current() == val) return;
	_llmSystemPrompt = val;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setLlmTemperature(double val) {
	if (!std::isfinite(val)) return;
	const auto clamped = std::clamp(val, 0.0, 2.0);
	if (_llmTemperature.current() == clamped) return;
	_llmTemperature = clamped;
	Ayu::Translator::TranslateManager::resetCache();
	saveDelayed();
}

void AyuSettings::setLlmUseContext(bool val) {
	if (_llmUseContext.current() == val) return;
	_llmUseContext = val;
	saveDelayed();
}

void AyuSettings::setHideRepliesToBlocked(bool val) {
	if (_hideRepliesToBlocked.current() == val) return;
	_hideRepliesToBlocked = val;
	FiltersCacheController::invalidateBlockedMessages();
	FiltersCacheController::fireUpdate();
	saveDelayed();
}

void AyuSettings::setShowForwardedOriginalDate(bool val) {
	if (_showForwardedOriginalDate.current() == val) return;
	_showForwardedOriginalDate = val;
	repaintApp();
	saveDelayed();
}

void AyuSettings::setShowPollVoteCountBeforeVote(bool val) {
	if (_showPollVoteCountBeforeVote.current() == val) return;
	_showPollVoteCountBeforeVote = val;
	repaintApp();
	saveDelayed();
}

void AyuSettings::setBlockDangerousAutoDownload(bool val) {
	if (_blockDangerousAutoDownload.current() == val) return;
	_blockDangerousAutoDownload = val;
	saveDelayed();
}

void AyuSettings::setShowReminderInContextMenu(ContextMenuVisibility val) {
	if (_showReminderInContextMenu.current() == val) return;
	_showReminderInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setShowDeleteDownloadedInContextMenu(ContextMenuVisibility val) {
	if (_showDeleteDownloadedInContextMenu.current() == val) return;
	_showDeleteDownloadedInContextMenu = val;
	saveDelayed();
}

void AyuSettings::setQuickAdminOnAvatarRightClick(bool val) {
	if (_quickAdminOnAvatarRightClick.current() == val) return;
	_quickAdminOnAvatarRightClick = val;
	saveDelayed();
}

void AyuSettings::setStripUrlTrackingParams(bool val) {
	if (_stripUrlTrackingParams.current() == val) return;
	_stripUrlTrackingParams = val;
	saveDelayed();
}

void AyuSettings::setLinkPreviewRules(std::vector<LinkPreviewRule> rules) {
	for (auto &rule : rules) {
		rule.match = rule.match.trimmed();
		rule.replacement = rule.replacement.trimmed();
	}
	std::erase_if(rules, [](const LinkPreviewRule &rule) {
		return rule.match.isEmpty() || rule.replacement.isEmpty();
	});
	if (_linkPreviewRules == rules) return;
	_linkPreviewRules = std::move(rules);
	saveDelayed();
}

void to_json(nlohmann::json &j, const AyuSettings &s) {
	auto ghostAccounts = nlohmann::json::object();
	for (const auto &[key, value] : s._ghostAccounts) {
		ghostAccounts[std::to_string(key)] = *value;
	}

	j = nlohmann::json{
		{"ghostModeSettings", ghostAccounts},
		{"useGlobalGhostMode", s._useGlobalGhostMode.current()},
		{"saveDeletedMessages", s._saveDeletedMessages.current()},
		{"saveMessagesHistory", s._saveMessagesHistory.current()},
		{"saveForBots", s._saveForBots.current()},
		{"shadowBanIds", s._shadowBanIds},
		{"filtersEnabled", s._filtersEnabled.current()},
		{"filtersEnabledInChats", s._filtersEnabledInChats.current()},
		{"hideFromBlocked", s._hideFromBlocked.current()},
		{"semiTransparentDeletedMessages", s._semiTransparentDeletedMessages.current()},
		{"disableAds", s._disableAds.current()},
		{"disableStories", s._disableStories.current()},
		{"disableCustomBackgrounds", s._disableCustomBackgrounds.current()},
		{"hidePremiumStatuses", s._hidePremiumStatuses.current()},
		{"showOnlyAddedEmojisAndStickers", s._showOnlyAddedEmojisAndStickers.current()},
		{"collapseSimilarChannels", s._collapseSimilarChannels.current()},
		{"hideSimilarChannels", s._hideSimilarChannels.current()},
		{"messageBubbleRadius", s._messageBubbleRadius.current()},
		{"disableOpenLinkWarning", s._disableOpenLinkWarning.current()},
		{"wideMultiplier", s._wideMultiplier.current()},
		{"spoofWebviewAsAndroid", s._spoofWebviewAsAndroid.current()},
		{"increaseWebviewHeight", s._increaseWebviewHeight.current()},
		{"increaseWebviewWidth", s._increaseWebviewWidth.current()},
		{"materialSwitches", s._materialSwitches.current()},
		{"removeMessageTail", s._removeMessageTail.current()},
		{"disableNotificationsDelay", s._disableNotificationsDelay.current()},
		{"localPremium", s._localPremium.current()},
		{"showChannelReactions", s._showChannelReactions.current()},
		{"showGroupReactions", s._showGroupReactions.current()},
		{"showPrivateChatReactions", s._showPrivateChatReactions.current()},
		{"appIcon", s._appIcon.current()},
		{"simpleQuotesAndReplies", s._simpleQuotesAndReplies.current()},
		{"hideFastShare", s._hideFastShare.current()},
		{"replaceBottomInfoWithIcons", s._replaceBottomInfoWithIcons.current()},
		{"deletedMark", s._deletedMark.current()},
		{"editedMark", s._editedMark.current()},
		{"unlimitedRecentStickers", s._unlimitedRecentStickers.current()},
		{"showReactionsPanelInContextMenu", s._showReactionsPanelInContextMenu.current()},
		{"showViewsPanelInContextMenu", s._showViewsPanelInContextMenu.current()},
		{"showHideMessageInContextMenu", s._showHideMessageInContextMenu.current()},
		{"showUserMessagesInContextMenu", s._showUserMessagesInContextMenu.current()},
		{"showMessageDetailsInContextMenu", s._showMessageDetailsInContextMenu.current()},
		{"showRepeatMessageInContextMenu", s._showRepeatMessageInContextMenu.current()},
		{"showAddFilterInContextMenu", s._showAddFilterInContextMenu.current()},
		{"showAttachButtonInMessageField", s._showAttachButtonInMessageField.current()},
		{"showCommandsButtonInMessageField", s._showCommandsButtonInMessageField.current()},
		{"showEmojiButtonInMessageField", s._showEmojiButtonInMessageField.current()},
		{"showMicrophoneButtonInMessageField", s._showMicrophoneButtonInMessageField.current()},
		{"showAutoDeleteButtonInMessageField", s._showAutoDeleteButtonInMessageField.current()},
		{"showGiftButtonInMessageField", s._showGiftButtonInMessageField.current()},
		{"showAiEditorButtonInMessageField", s._showAiEditorButtonInMessageField.current()},
		{"showAttachPopup", s._showAttachPopup.current()},
		{"showEmojiPopup", s._showEmojiPopup.current()},
		{"showMyProfileInDrawer", s._showMyProfileInDrawer.current()},
		{"showBotsInDrawer", s._showBotsInDrawer.current()},
		{"showNewGroupInDrawer", s._showNewGroupInDrawer.current()},
		{"showNewChannelInDrawer", s._showNewChannelInDrawer.current()},
		{"showContactsInDrawer", s._showContactsInDrawer.current()},
		{"showCallsInDrawer", s._showCallsInDrawer.current()},
		{"showSavedMessagesInDrawer", s._showSavedMessagesInDrawer.current()},
		{"showLReadToggleInDrawer", s._showLReadToggleInDrawer.current()},
		{"showSReadToggleInDrawer", s._showSReadToggleInDrawer.current()},
		{"showNightModeToggleInDrawer", s._showNightModeToggleInDrawer.current()},
		{"showGhostToggleInDrawer", s._showGhostToggleInDrawer.current()},
		{"showStreamerToggleInDrawer", s._showStreamerToggleInDrawer.current()},
		{"showGhostToggleInTray", s._showGhostToggleInTray.current()},
		{"showStreamerToggleInTray", s._showStreamerToggleInTray.current()},
		{"monoFont", s._monoFont.current()},
		{"hideNotificationCounters", s._hideNotificationCounters.current()},
		{"hideNotificationBadge", s._hideNotificationBadge.current()},
		{"hideAllChatsFolder", s._hideAllChatsFolder.current()},
		{"channelBottomButton", s._channelBottomButton.current()},
		{"quickAdminShortcuts", s._quickAdminShortcuts.current()},
		{"disableGreetingSticker", s._disableGreetingSticker.current()},
		{"showPeerId", s._showPeerId.current()},
		{"showMessageSeconds", s._showMessageSeconds.current()},
		{"showMessageShot", s._showMessageShot.current()},
		{"filterZalgo", s._filterZalgo.current()},
		{"stickerConfirmation", s._stickerConfirmation.current()},
		{"gifConfirmation", s._gifConfirmation.current()},
		{"voiceConfirmation", s._voiceConfirmation.current()},
		{"roundConfirmation", s._roundConfirmation.current()},
		{"translationProvider", s._translationProvider.current()},
		{"adaptiveCoverColor", s._adaptiveCoverColor.current()},
		{"improveLinkPreviews", s._improveLinkPreviews.current()},
		{"crashReporting", s._crashReporting.current()},
		{"avatarCorners", s._avatarCorners.current()},
		{"singleCornerRadius", s._singleCornerRadius.current()},
		{"streamerMode", s._streamerMode.current()},
		{"keepOriginalAfterTranslation", s._keepOriginalAfterTranslation.current()},
		{"deepLMode", s._deepLMode.current()},
		{"deepLFormality", s._deepLFormality.current()},
		{"deepLxCustomApi", s._deepLxCustomApi.current()},
		{"llmApiFormat", s._llmApiFormat.current()},
		{"llmApiUrl", s._llmApiUrl.current()},
		{"llmModel", s._llmModel.current()},
		{"llmSystemPrompt", s._llmSystemPrompt.current()},
		{"llmTemperature", s._llmTemperature.current()},
		{"llmUseContext", s._llmUseContext.current()},
		{"hideRepliesToBlocked", s._hideRepliesToBlocked.current()},
		{"showForwardedOriginalDate", s._showForwardedOriginalDate.current()},
		{"showPollVoteCountBeforeVote", s._showPollVoteCountBeforeVote.current()},
		{"blockDangerousAutoDownload", s._blockDangerousAutoDownload.current()},
		{"showReminderInContextMenu", s._showReminderInContextMenu.current()},
		{"showDeleteDownloadedInContextMenu", s._showDeleteDownloadedInContextMenu.current()},
		{"quickAdminOnAvatarRightClick", s._quickAdminOnAvatarRightClick.current()},
		{"stripUrlTrackingParams", s._stripUrlTrackingParams.current()},
		{"linkPreviewRules", s._linkPreviewRules},
		{"messageShotSettings", s._messageShotSettings}
	};
}

void from_json(const nlohmann::json &j, AyuSettings &s) {
	AyuSettings defaults;

	if (j.contains("ghostModeSettings") && j["ghostModeSettings"].is_object()) {
		s._ghostAccounts.clear();
		for (auto &[key, value] : j["ghostModeSettings"].items()) {
			auto account = std::make_unique<GhostModeAccountSettings>();
			value.get_to(*account);
			s._ghostAccounts[std::stoull(key)] = std::move(account);
		}
	}

	s._useGlobalGhostMode = j.value("useGlobalGhostMode", defaults._useGlobalGhostMode.current());
	s._saveDeletedMessages = j.value("saveDeletedMessages", defaults._saveDeletedMessages.current());
	s._saveMessagesHistory = j.value("saveMessagesHistory", defaults._saveMessagesHistory.current());
	s._saveForBots = j.value("saveForBots", defaults._saveForBots.current());
	s._shadowBanIds = j.value("shadowBanIds", defaults._shadowBanIds);
	s._filtersEnabled = j.value("filtersEnabled", defaults._filtersEnabled.current());
	s._filtersEnabledInChats = j.value("filtersEnabledInChats", defaults._filtersEnabledInChats.current());
	s._hideFromBlocked = j.value("hideFromBlocked", defaults._hideFromBlocked.current());
	s._semiTransparentDeletedMessages = j.value("semiTransparentDeletedMessages", defaults._semiTransparentDeletedMessages.current());
	s._disableAds = j.value("disableAds", defaults._disableAds.current());
	s._disableStories = j.value("disableStories", defaults._disableStories.current());
	s._disableCustomBackgrounds = j.value("disableCustomBackgrounds", defaults._disableCustomBackgrounds.current());
	s._hidePremiumStatuses = j.value("hidePremiumStatuses", defaults._hidePremiumStatuses.current());
	s._showOnlyAddedEmojisAndStickers = j.value("showOnlyAddedEmojisAndStickers", defaults._showOnlyAddedEmojisAndStickers.current());
	s._collapseSimilarChannels = j.value("collapseSimilarChannels", defaults._collapseSimilarChannels.current());
	s._hideSimilarChannels = j.value("hideSimilarChannels", defaults._hideSimilarChannels.current());
	s._messageBubbleRadius = j.value("messageBubbleRadius", defaults._messageBubbleRadius.current());
	s._disableOpenLinkWarning = j.value("disableOpenLinkWarning", defaults._disableOpenLinkWarning.current());
	s._wideMultiplier = j.value("wideMultiplier", defaults._wideMultiplier.current());
	s._spoofWebviewAsAndroid = j.value("spoofWebviewAsAndroid", defaults._spoofWebviewAsAndroid.current());
	s._increaseWebviewHeight = j.value("increaseWebviewHeight", defaults._increaseWebviewHeight.current());
	s._increaseWebviewWidth = j.value("increaseWebviewWidth", defaults._increaseWebviewWidth.current());
	s._materialSwitches = j.value("materialSwitches", defaults._materialSwitches.current());
	s._removeMessageTail = j.value("removeMessageTail", defaults._removeMessageTail.current());
	s._disableNotificationsDelay = j.value("disableNotificationsDelay", defaults._disableNotificationsDelay.current());
	s._localPremium = j.value("localPremium", defaults._localPremium.current());
	s._showChannelReactions = j.value("showChannelReactions", defaults._showChannelReactions.current());
	s._showGroupReactions = j.value("showGroupReactions", defaults._showGroupReactions.current());
	s._showPrivateChatReactions = j.value("showPrivateChatReactions", defaults._showPrivateChatReactions.current());
	s._appIcon = j.value("appIcon", defaults._appIcon.current());
	s._simpleQuotesAndReplies = j.value("simpleQuotesAndReplies", defaults._simpleQuotesAndReplies.current());
	s._hideFastShare = j.value("hideFastShare", defaults._hideFastShare.current());
	s._replaceBottomInfoWithIcons = j.value("replaceBottomInfoWithIcons", defaults._replaceBottomInfoWithIcons.current());
	s._deletedMark = j.value("deletedMark", defaults._deletedMark.current());
	s._editedMark = j.value("editedMark", defaults._editedMark.current());
	s._unlimitedRecentStickers = j.value("unlimitedRecentStickers", defaults._unlimitedRecentStickers.current());
	s._showReactionsPanelInContextMenu = j.value("showReactionsPanelInContextMenu", defaults._showReactionsPanelInContextMenu.current());
	s._showViewsPanelInContextMenu = j.value("showViewsPanelInContextMenu", defaults._showViewsPanelInContextMenu.current());
	s._showHideMessageInContextMenu = j.value("showHideMessageInContextMenu", defaults._showHideMessageInContextMenu.current());
	s._showUserMessagesInContextMenu = j.value("showUserMessagesInContextMenu", defaults._showUserMessagesInContextMenu.current());
	s._showMessageDetailsInContextMenu = j.value("showMessageDetailsInContextMenu", defaults._showMessageDetailsInContextMenu.current());
	s._showRepeatMessageInContextMenu = j.value("showRepeatMessageInContextMenu", defaults._showRepeatMessageInContextMenu.current());
	s._showAddFilterInContextMenu = j.value("showAddFilterInContextMenu", defaults._showAddFilterInContextMenu.current());
	s._showAttachButtonInMessageField = j.value("showAttachButtonInMessageField", defaults._showAttachButtonInMessageField.current());
	s._showCommandsButtonInMessageField = j.value("showCommandsButtonInMessageField", defaults._showCommandsButtonInMessageField.current());
	s._showEmojiButtonInMessageField = j.value("showEmojiButtonInMessageField", defaults._showEmojiButtonInMessageField.current());
	s._showMicrophoneButtonInMessageField = j.value("showMicrophoneButtonInMessageField", defaults._showMicrophoneButtonInMessageField.current());
	s._showAutoDeleteButtonInMessageField = j.value("showAutoDeleteButtonInMessageField", defaults._showAutoDeleteButtonInMessageField.current());
	s._showGiftButtonInMessageField = j.value("showGiftButtonInMessageField", defaults._showGiftButtonInMessageField.current());
	s._showAiEditorButtonInMessageField = j.value("showAiEditorButtonInMessageField", defaults._showAiEditorButtonInMessageField.current());
	s._showAttachPopup = j.value("showAttachPopup", defaults._showAttachPopup.current());
	s._showEmojiPopup = j.value("showEmojiPopup", defaults._showEmojiPopup.current());
	s._showMyProfileInDrawer = j.value("showMyProfileInDrawer", defaults._showMyProfileInDrawer.current());
	s._showBotsInDrawer = j.value("showBotsInDrawer", defaults._showBotsInDrawer.current());
	s._showNewGroupInDrawer = j.value("showNewGroupInDrawer", defaults._showNewGroupInDrawer.current());
	s._showNewChannelInDrawer = j.value("showNewChannelInDrawer", defaults._showNewChannelInDrawer.current());
	s._showContactsInDrawer = j.value("showContactsInDrawer", defaults._showContactsInDrawer.current());
	s._showCallsInDrawer = j.value("showCallsInDrawer", defaults._showCallsInDrawer.current());
	s._showSavedMessagesInDrawer = j.value("showSavedMessagesInDrawer", defaults._showSavedMessagesInDrawer.current());
	s._showLReadToggleInDrawer = j.value("showLReadToggleInDrawer", defaults._showLReadToggleInDrawer.current());
	s._showSReadToggleInDrawer = j.value("showSReadToggleInDrawer", defaults._showSReadToggleInDrawer.current());
	s._showNightModeToggleInDrawer = j.value("showNightModeToggleInDrawer", defaults._showNightModeToggleInDrawer.current());
	s._showGhostToggleInDrawer = j.value("showGhostToggleInDrawer", defaults._showGhostToggleInDrawer.current());
	s._showStreamerToggleInDrawer = j.value("showStreamerToggleInDrawer", defaults._showStreamerToggleInDrawer.current());
	s._showGhostToggleInTray = j.value("showGhostToggleInTray", defaults._showGhostToggleInTray.current());
	s._showStreamerToggleInTray = j.value("showStreamerToggleInTray", defaults._showStreamerToggleInTray.current());
	s._monoFont = j.value("monoFont", defaults._monoFont.current());
	s._hideNotificationCounters = j.value("hideNotificationCounters", defaults._hideNotificationCounters.current());
	s._hideNotificationBadge = j.value("hideNotificationBadge", defaults._hideNotificationBadge.current());
	s._hideAllChatsFolder = j.value("hideAllChatsFolder", defaults._hideAllChatsFolder.current());
	s._channelBottomButton = j.value("channelBottomButton", defaults._channelBottomButton.current());
	s._quickAdminShortcuts = j.value("quickAdminShortcuts", defaults._quickAdminShortcuts.current());
	s._disableGreetingSticker = j.value("disableGreetingSticker", defaults._disableGreetingSticker.current());
	s._showPeerId = j.value("showPeerId", defaults._showPeerId.current());
	s._showMessageSeconds = j.value("showMessageSeconds", defaults._showMessageSeconds.current());
	s._showMessageShot = j.value("showMessageShot", defaults._showMessageShot.current());
	s._filterZalgo = j.value("filterZalgo", defaults._filterZalgo.current());
	s._stickerConfirmation = j.value("stickerConfirmation", defaults._stickerConfirmation.current());
	s._gifConfirmation = j.value("gifConfirmation", defaults._gifConfirmation.current());
	s._voiceConfirmation = j.value("voiceConfirmation", defaults._voiceConfirmation.current());
	s._roundConfirmation = j.value("roundConfirmation", defaults._roundConfirmation.current());
	s._translationProvider = j.value("translationProvider", defaults._translationProvider.current());
	s._adaptiveCoverColor = j.value("adaptiveCoverColor", defaults._adaptiveCoverColor.current());
	s._improveLinkPreviews = j.value("improveLinkPreviews", defaults._improveLinkPreviews.current());
	s._crashReporting = j.value("crashReporting", defaults._crashReporting.current());
	s._avatarCorners = j.value("avatarCorners", defaults._avatarCorners.current());
	s._singleCornerRadius = j.value("singleCornerRadius", defaults._singleCornerRadius.current());
	s._streamerMode = j.value("streamerMode", defaults._streamerMode.current());
	s._keepOriginalAfterTranslation = j.value("keepOriginalAfterTranslation", defaults._keepOriginalAfterTranslation.current());
	s._deepLMode = j.value("deepLMode", defaults._deepLMode.current());
	s._deepLFormality = j.value("deepLFormality", defaults._deepLFormality.current());
	s._deepLxCustomApi = j.value("deepLxCustomApi", defaults._deepLxCustomApi.current()).trimmed();
	s._llmApiFormat = j.value("llmApiFormat", defaults._llmApiFormat.current());
	s._llmApiUrl = j.value("llmApiUrl", defaults._llmApiUrl.current()).trimmed();
	s._llmModel = j.value("llmModel", defaults._llmModel.current()).trimmed();
	s._llmSystemPrompt = j.value("llmSystemPrompt", defaults._llmSystemPrompt.current());
	s._llmTemperature = j.value("llmTemperature", defaults._llmTemperature.current());
	s._llmUseContext = j.value("llmUseContext", defaults._llmUseContext.current());
	s._hideRepliesToBlocked = j.value("hideRepliesToBlocked", defaults._hideRepliesToBlocked.current());
	s._showForwardedOriginalDate = j.value("showForwardedOriginalDate", defaults._showForwardedOriginalDate.current());
	s._showPollVoteCountBeforeVote = j.value("showPollVoteCountBeforeVote", defaults._showPollVoteCountBeforeVote.current());
	s._blockDangerousAutoDownload = j.value("blockDangerousAutoDownload", defaults._blockDangerousAutoDownload.current());
	s._showReminderInContextMenu = j.value("showReminderInContextMenu", defaults._showReminderInContextMenu.current());
	s._showDeleteDownloadedInContextMenu = j.value("showDeleteDownloadedInContextMenu", defaults._showDeleteDownloadedInContextMenu.current());
	s._quickAdminOnAvatarRightClick = j.value("quickAdminOnAvatarRightClick", defaults._quickAdminOnAvatarRightClick.current());
	s._stripUrlTrackingParams = j.value("stripUrlTrackingParams", defaults._stripUrlTrackingParams.current());
	if (j.contains("linkPreviewRules") && j["linkPreviewRules"].is_array()) {
		s._linkPreviewRules = j["linkPreviewRules"].get<std::vector<LinkPreviewRule>>();
	}

	if (j.contains("messageShotSettings") && j["messageShotSettings"].is_object()) {
		j["messageShotSettings"].get_to(s._messageShotSettings);
	}
}

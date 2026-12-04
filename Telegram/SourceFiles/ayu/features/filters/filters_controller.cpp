// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026

#include "ayu/features/filters/filters_controller.h"

#include "ayu/ayu_settings.h"
#include "ayu/features/filters/filters_cache_controller.h"
#include "ayu/features/filters/filters_utils.h"
#include "ayu/utils/telegram_helpers.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "unicode/regex.h"

#include <memory>
#include <unordered_set>

namespace FiltersController {

std::unordered_set<long long> showingFilteredMessages;

bool filterBlocked(const not_null<HistoryItem*> item) {
	if (item->from() != item->history()->peer) {
		if (isBlocked(item)) {
			return true;
		}
	}
	if (const auto bot = item->viaBot()) {
		if (isBlocked(bot)) {
			return true;
		}
	}
	return false;
}

namespace {

constexpr auto kRegexTimeLimitSteps = int32_t(2000);
constexpr auto kRegexStackLimitBytes = int32_t(256 * 1024);

[[nodiscard]] bool hasApplicablePatterns(
		long long dialogId,
		const FiltersCacheController::Cache &cache) {
	const auto i = cache.patternsByDialogId.find(dialogId);
	if (i != cache.patternsByDialogId.end() && !i->second.empty()) {
		return true;
	}
	if (cache.sharedPatterns.empty()) {
		return false;
	}
	const auto exclusions = cache.exclusionsByDialogId.find(dialogId);
	if (exclusions == cache.exclusionsByDialogId.end()) {
		return true;
	}
	return exclusions->second.size() < cache.sharedPatterns.size();
}

} // namespace

std::optional<bool> isFiltered(
		const QString &str,
		long long dialogId,
		const std::shared_ptr<const FiltersCacheController::Cache> &cache) {
	if (str.isEmpty()) {
		return std::nullopt;
	}

	const auto icuStr = icu::UnicodeString(
		false,
		reinterpret_cast<const UChar*>(str.constData()),
		static_cast<int32_t>(str.length()));

	const auto matches = [&](const ReversiblePattern &pattern)
	{
		UErrorCode status = U_ZERO_ERROR;

		const auto matcher = std::unique_ptr<icu::RegexMatcher>(pattern.pattern->matcher(icuStr, status));
		if (U_FAILURE(status) || !matcher) {
			LOG(("FILTER FAILED: %1").arg(u_errorName(status)));
			return false;
		}
		matcher->setTimeLimit(kRegexTimeLimitSteps, status);
		matcher->setStackLimit(kRegexStackLimitBytes, status);
		if (U_FAILURE(status)) {
			LOG(("FILTER LIMIT FAILED: %1").arg(u_errorName(status)));
			return false;
		}

		const auto match = matcher->find(status);
		if (U_FAILURE(status)) {
			LOG(("FILTER MATCH ABORTED: %1").arg(u_errorName(status)));
			return false;
		}
		const auto reversed = pattern.reversed;

		if ((!reversed && match) || (reversed && !match)) {
			return true;
		}
		return false;
	};

	const auto i = cache->patternsByDialogId.find(dialogId);
	if (i != cache->patternsByDialogId.end()) {
		for (const auto &pattern : i->second) {
			if (matches(pattern)) {
				return true;
			}
		}
	}

	const auto exclusions = cache->exclusionsByDialogId.find(dialogId);
	if (!cache->sharedPatterns.empty()) {
		for (const auto &pattern : cache->sharedPatterns) {
			if (exclusions != cache->exclusionsByDialogId.end() && exclusions->second.contains(pattern)) {
				continue;
			}
			if (matches(pattern.pattern)) {
				return true;
			}
		}
	}
	return false;
}

bool isEnabled(not_null<PeerData*> peer) {
	const auto &settings = AyuSettings::getInstance();
	return settings.filtersEnabled() && (settings.filtersEnabledInChats() || peer->isBroadcast());
}

bool isBlocked(const not_null<HistoryItem*> item) {
	const auto &settings = AyuSettings::getInstance();
	if (!settings.filtersEnabled()) {
		return false;
	}

	const auto isShadowBanned = [&](PeerData *peer) {
		return peer
			&& (peer->isUser() || peer->isBroadcast())
			&& settings.isShadowBanned(getDialogIdFromPeer(peer));
	};

	auto shadowBanMatched = false;
	const auto blocked = [&]() -> bool {
		if (isShadowBanned(item->from())
			&& item->from()->id != item->history()->peer->id) {
			shadowBanMatched = true;
			return true;
		}

		if (const auto user = item->from()->asUser()) {
			if (user->isBlocked()) {
				// don't hide messages if it's a dialog with blocked user
				return user->id != item->history()->peer->id;
			}
		}

		if (const auto forwarded = item->Get<HistoryMessageForwarded>()) {
			if (const auto originalSender = forwarded->originalSender) {
				const auto originalShadowBanned = isShadowBanned(originalSender);
				const auto originalUser = originalSender->asUser();
				if (originalShadowBanned
					|| (originalUser && originalUser->isBlocked())) {
					shadowBanMatched = originalShadowBanned;
					return true;
				}
			}
		}
		return false;
	}();

	if ((shadowBanMatched || settings.hideFromBlocked()) && blocked) {
		return true;
	}

	if (settings.hideRepliesToBlocked() && !item->out()) {
		if (const auto reply = item->Get<HistoryMessageReply>()) {
			const auto isTopicRootHeader = reply->topicPost()
				&& !reply->externalPeerId()
				&& !reply->fields().externalSenderId
				&& !reply->manualQuote()
				&& (reply->messageId() == reply->topMessageId());
			if (!isTopicRootHeader) {
				PeerData *repliedFrom = nullptr;
				if (const auto resolved = reply->resolvedMessage.get()) {
					repliedFrom = resolved->from();
				} else if (const auto replyId = reply->messageId()) {
					const auto peerId = reply->externalPeerId()
						? reply->externalPeerId()
						: item->history()->peer->id;
					if (const auto local = item->history()->owner().message(
							peerId,
							replyId)) {
						repliedFrom = local->from();
					}
				}
				if (!repliedFrom) {
					if (const auto externalSenderId = reply->fields().externalSenderId) {
						repliedFrom = item->history()->owner().peerLoaded(
							externalSenderId);
					}
				}
				if (repliedFrom
					&& repliedFrom->id != item->history()->peer->id) {
					if (isShadowBanned(repliedFrom)) {
						return true;
					}
					if (const auto user = repliedFrom->asUser()) {
						if (user->isBlocked()) {
							return true;
						}
					}
				}
			}
		}
	}

	return false;
}

bool isBlocked(const not_null<PeerData*> peer) {
	const auto &settings = AyuSettings::getInstance();
	return settings.filtersEnabled() &&
	(
		(peer->isUser() && peer->asUser()->isBlocked() && settings.hideFromBlocked()) ||
		((peer->isUser() || peer->isBroadcast()) && settings.isShadowBanned(getDialogIdFromPeer(peer)))
	);
}

bool filtered(const not_null<HistoryItem*> item) {
	const auto &settings = AyuSettings::getInstance();
	if (!settings.filtersEnabled()) {
		return false;
	}

	if (!showingFilteredMessages.empty()
		&& showingFilteredMessages.contains(item->history()->peer->id.value)) {
		return false;
	}

	if (item->out()) {
		return false;
	}

	if (filterBlocked(item)) {
		FiltersCacheController::putHiddenBlockedMessage(item);
		return true;
	}

	if (!isEnabled(item->history()->peer)) return false;

	const auto cached = FiltersCacheController::isFiltered(item);
	if (cached.has_value()) {
		return *cached;
	}
	const auto cache = FiltersCacheController::snapshot();
	const auto dialogId = getDialogIdFromPeer(item->history()->peer);
	if (!hasApplicablePatterns(dialogId, *cache)) {
		return false;
	}
	const auto group = item->history()->owner().groups().find(item);
	const auto res = isFiltered(
		FilterUtils::extractAllText(item, group),
		dialogId,
		cache);

	// sometimes item has empty text.
	// so we cache result only if
	// processed item is filterable
	if (res.has_value()) {
		FiltersCacheController::putFiltered(item, group, *res, cache);
		return *res;
	}
	return false;
}

std::optional<bool> filteredMessagesShown(not_null<PeerData*> peer) {
	if (!showingFilteredMessages.contains(peer->id.value)
		&& !FiltersCacheController::hasFilteredMessages(peer)) {
		return std::nullopt;
	}
	return showingFilteredMessages.contains(peer->id.value);
}

void toggleFilteredMessagesShown(not_null<PeerData*> peer) {
	if (showingFilteredMessages.contains(peer->id.value)) {
		showingFilteredMessages.erase(peer->id.value);
	} else {
		showingFilteredMessages.insert(peer->id.value);
	}
	FiltersCacheController::fireUpdate();
}

void invalidate(not_null<HistoryItem*> item) {
	const auto &settings = AyuSettings::getInstance();
	if (!settings.filtersEnabled()) {
		return;
	}

	FiltersCacheController::invalidate(item);
}

}

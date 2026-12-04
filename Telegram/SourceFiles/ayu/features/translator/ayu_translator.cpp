// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/translator/ayu_translator.h"

#include "api/api_text_entities.h"
#include "ayu/features/translator/implementations/deepl.h"
#include "ayu/features/translator/implementations/google.h"
#include "ayu/features/translator/implementations/llm.h"
#include "ayu/features/translator/implementations/yandex.h"
#include "base/weak_ptr.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/view/history_view_element.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QString>
#include <algorithm>

// todo: expose available languages from current translator and use in `ChooseTranslateToBox`

namespace Ayu::Translator {
namespace {

constexpr auto kMaxLlmContextMessages = size_t(5);
constexpr auto kMaxLlmContextMessageLength = qsizetype(1000);
constexpr auto kMaxLlmContextScanMessages = 200;

[[nodiscard]] QString TruncateUtf16(const QString &text, qsizetype maxLen) {
	if (text.size() <= maxLen) {
		return text;
	}
	auto len = maxLen;
	if ((len > 0) && text[len - 1].isHighSurrogate()) {
		--len;
	}
	return text.left(len);
}

[[nodiscard]] PeerData *ResolvePeerFromInputMTP(
		not_null<Data::Session*> owner,
		const MTPInputPeer &input) {
	if (const auto peer = Data::PeerFromInputMTP(owner, input)) {
		return peer;
	}
	return input.match([&](const MTPDinputPeerUserFromMessage &data) {
		return owner->peerLoaded(peerFromUser(data.vuser_id()));
	}, [&](const MTPDinputPeerChannelFromMessage &data) {
		return owner->peerLoaded(peerFromChannel(data.vchannel_id()));
	}, [](const auto &) {
		return static_cast<PeerData*>(nullptr);
	});
}

BaseTranslator *translatorForProvider(TranslationProvider provider) {
	switch (provider) {
	case TranslationProvider::Yandex:
		return &YandexTranslator::instance();
	case TranslationProvider::Google:
		return &GoogleTranslator::instance();
	case TranslationProvider::DeepL:
		return &DeepLTranslator::instance();
	case TranslationProvider::Llm:
		return &LlmTranslator::instance();
	case TranslationProvider::Telegram:
	case TranslationProvider::Native:
		return nullptr;
	}
	return nullptr;
}

[[nodiscard]] std::vector<QString> CollectContextMessages(
		not_null<HistoryItem*> targetItem) {
	auto collected = std::vector<QString>();
	collected.reserve(kMaxLlmContextMessages);
	const auto targetTopicRoot = targetItem->topicRootId();
	auto scanned = 0;

	const auto tryCollect = [&](not_null<HistoryItem*> candidate) {
		++scanned;
		if (candidate->isService()
			|| candidate->isEmpty()
			|| (candidate->topicRootId() != targetTopicRoot)) {
			return (scanned >= kMaxLlmContextScanMessages);
		}
		auto text = candidate->originalText().text.trimmed();
		if (text.isEmpty()) {
			return (scanned >= kMaxLlmContextScanMessages);
		}
		text = TruncateUtf16(text, kMaxLlmContextMessageLength);
		collected.push_back(std::move(text));
		return (collected.size() >= kMaxLlmContextMessages)
			|| (scanned >= kMaxLlmContextScanMessages);
	};

	if (const auto view = targetItem->mainView()) {
		for (auto prev = view->previousInBlocks()
			; prev
			; prev = prev->previousInBlocks()) {
			if (tryCollect(prev->data())) {
				break;
			}
		}
	} else {
		const auto history = targetItem->history();
		for (auto blockIt = history->blocks.rbegin()
			; blockIt != history->blocks.rend()
				&& (collected.size() < kMaxLlmContextMessages)
				&& (scanned < kMaxLlmContextScanMessages)
			; ++blockIt) {
			const auto &messages = (*blockIt)->messages;
			if (!messages.empty()
				&& (messages.front()->data()->id >= targetItem->id)) {
				continue;
			}
			for (auto msgIt = messages.rbegin()
				; msgIt != messages.rend()
				; ++msgIt) {
				const auto candidate = (*msgIt)->data();
				if (candidate->id >= targetItem->id) {
					continue;
				}
				if (tryCollect(candidate)) {
					break;
				}
			}
		}
	}

	std::reverse(collected.begin(), collected.end());
	return collected;
}

} // namespace

TranslateManager::Builder::Builder(
	TranslateManager &manager,
	Main::Session *session,
	const MTPflags<MTPmessages_translateText::Flags> &flags,
	const MTPInputPeer &peer,
	const MTPVector<MTPint> &id,
	const MTPVector<MTPTextWithEntities> &text,
	const MTPstring &to_lang,
	TranslationProvider provider
)
	: _manager(&manager)
	  , _session(session)
	  , _flags(flags)
	  , _peer(peer)
	  , _idList(id)
	  , _text(text)
	  , _toLang(to_lang)
	  , _provider(provider) {
}

TranslateManager::Builder &TranslateManager::Builder::done(std::function<void(const Result &)> cb) {
	_done = std::move(cb);
	return *this;
}

TranslateManager::Builder &TranslateManager::Builder::fail(std::function<void(const MTP::Error &)> cb) {
	_fail = std::move(cb);
	return *this;
}

TranslateManager::Builder &TranslateManager::Builder::fail(std::function<void()> cb) {
	_fail = [cb = std::move(cb)](const MTP::Error &)
	{
		cb();
	};
	return *this;
}

mtpRequestId TranslateManager::Builder::send() {
	return _manager->performTranslation(*this);
}

TranslateManager::Builder TranslateManager::request(
	Main::Session *session,
	const MTPflags<MTPmessages_translateText::Flags> &flags,
	const MTPInputPeer &peer,
	const MTPVector<MTPint> &id,
	const MTPVector<MTPTextWithEntities> &text,
	const MTPstring &to_lang,
	TranslationProvider provider
) {
	return Builder(*this, session, flags, peer, id, text, to_lang, provider);
}

mtpRequestId TranslateManager::performTranslation(Builder &req) {
	const auto id = _nextId++;
	_pending.emplace(
		id,
		Pending{
			.done = std::move(req._done),
			.fail = std::move(req._fail),
		}
	);

	std::vector<QString> cacheKeys;
	std::vector<TextWithEntities> resultTexts;
	std::vector<int> uncachedIndices;
	std::vector<TextWithEntities> uncachedTexts;

	const auto toLang = qs(req._toLang);
	const auto fromLang = u"auto"_q;

	const auto peerData = (req.session() && !req.ids().v.isEmpty())
		? ResolvePeerFromInputMTP(&req.session()->data(), req.peer())
		: nullptr;
	auto contextMessages = std::vector<QString>();
	const auto &settings = AyuSettings::getInstance();
	if ((req._provider == TranslationProvider::Llm)
		&& settings.llmUseContext()
		&& peerData
		&& (req.ids().v.size() == 1)) {
		const auto msgId = MsgId(req.ids().v[0].v);
		if (const auto message = req.session()->data().message(
				peerData->id,
				msgId)) {
			contextMessages = CollectContextMessages(message);
		}
	}
	const auto skipCache = !contextMessages.empty();

	if (!req.texts().v.isEmpty()) {
		for (int i = 0; i < req.texts().v.size(); ++i) {
			const auto text = qs(req.texts().v[i].data().vtext());

			// todo: entities are not considered in cache key
			const auto key = skipCache
				? QString()
				: generateCacheKey(text, fromLang, toLang);
			cacheKeys.push_back(key);

			const auto cached = (!skipCache && !key.isEmpty())
				? getFromCache(key)
				: std::nullopt;
			if (cached) {
				resultTexts.push_back(cached->translatedText);
			} else {
				const auto entities = Api::EntitiesFromMTP(
					req.session(),
					req.texts().v[i].data().ventities().v);
				resultTexts.push_back({});
				uncachedIndices.push_back(i);
				uncachedTexts.push_back(TextWithEntities{
					.text = text,
					.entities = entities,
				});
			}
		}
	} else if (peerData) {
		for (int i = 0; i < req.ids().v.size(); ++i) {
			const auto msgId = req.ids().v[i].v;
			const auto message = req.session()->data().message(
				peerData->id,
				msgId);
			if (message) {
				const auto key = skipCache
					? QString()
					: generateMessageCacheKey(
						peerData->id,
						msgId,
						fromLang,
						toLang);
				cacheKeys.push_back(key);

				const auto cached = (!skipCache && !key.isEmpty())
					? getFromCache(key)
					: std::nullopt;
				if (cached) {
					resultTexts.push_back(cached->translatedText);
				} else {
					resultTexts.push_back({});
					uncachedIndices.push_back(i);
					uncachedTexts.push_back(message->originalText());
				}
			} else {
				// todo: ??
				cacheKeys.push_back(QString());
				resultTexts.push_back({});
			}
		}
	}

	if (resultTexts.empty() || toLang.isEmpty()) {
		triggerFail(id);
		return id;
	}

	if (uncachedTexts.empty()) {
		auto vec = QVector<MTPTextWithEntities>();
		vec.reserve(resultTexts.size());
		for (const auto &translatedText : resultTexts) {
			vec.push_back(MTP_textWithEntities(
				MTP_string(translatedText.text),
				Api::EntitiesToMTP(req.session(), translatedText.entities)));
		}
		const auto result = MTP_messages_translateResult(MTP_vector<MTPTextWithEntities>(vec));
		triggerDone(id, result);
		return id;
	}

	const auto hasSession = (req.session() != nullptr);
	const auto weakSession = hasSession
		? base::make_weak(req.session())
		: base::weak_ptr<Main::Session>();

	CallbackSuccess onSuccess = [this, id, resultTexts = std::move(resultTexts), cacheKeys = std::move(cacheKeys),
			uncachedIndices = std::move(uncachedIndices), hasSession, weakSession, skipCache](
			const std::vector<TextWithEntities> &translated) mutable
	{
		const auto session = weakSession.get();
		if (hasSession && !session) {
			_pending.erase(id);
			return;
		}
		for (size_t i = 0; i < translated.size() && i < uncachedIndices.size(); ++i) {
			const auto index = uncachedIndices[i];
			resultTexts[index] = translated[i];

			const auto &key = cacheKeys[index];
			if (!skipCache && !key.isEmpty()) {
				insertToCache(
					key,
					CacheEntry{
						.translatedText = translated[i],
					}
				);
			}
		}

		auto vec = QVector<MTPTextWithEntities>();
		vec.reserve(resultTexts.size());
		for (const auto &translatedText : resultTexts) {
			vec.push_back(MTP_textWithEntities(
				MTP_string(translatedText.text),
				Api::EntitiesToMTP(session, translatedText.entities)));
		}
		const auto result = MTP_messages_translateResult(MTP_vector<MTPTextWithEntities>(vec));
		triggerDone(id, result);
	};

	CallbackFail onFail = [this, id, hasSession, weakSession]
	{
		if (hasSession && !weakSession) {
			_pending.erase(id);
			return;
		}
		triggerFail(id);
	};

	const auto args = StartTranslationArgs{
		.session = req.session(),
		.requestData = {
			.flags = req.flags(),
			.peer = req.peer(),
			.idList = req.ids(),
			.text = req.texts(),
			.toLang = req.toLang(),
		},
		.parsedData = {
			.texts = std::move(uncachedTexts),
			.contextMessages = std::move(contextMessages),
			.fromLang = fromLang,
			.toLang = toLang,
		},
		.onSuccess = std::move(onSuccess),
		.onFail = std::move(onFail),
	};

	const auto it = _pending.find(id);
	if (it != _pending.end()) {
		const auto translator = translatorForProvider(req._provider);
		if (!translator) {
			triggerFail(id);
			return id;
		}
		translator->startTranslation(args);
	}

	return id;
}

bool TranslateManager::triggerDone(mtpRequestId id, const Result &result) {
	const auto it = _pending.find(id);
	if (it == _pending.end()) return false;
	auto cb = std::move(it->second.done);
	_pending.erase(it);
	if (cb) cb(result);
	return true;
}

bool TranslateManager::triggerFail(mtpRequestId id) {
	const auto it = _pending.find(id);
	if (it == _pending.end()) return false;
	auto cb = std::move(it->second.fail);
	_pending.erase(it);
	if (cb) cb(MTP::Error(MTP::Error::MTPLocal("RESPONSE_PARSE_FAILED", "Error parse failed.")));
	return true;
}

void TranslateManager::resetCache() {
	if (!instance) {
		return;
	}
	instance->_cacheList.clear();
	instance->_cacheMap.clear();

	// todo: remove all running requests
}

TranslateManager *TranslateManager::currentInstance() {
	return instance;
}

TranslateManager *TranslateManager::instance = nullptr;

void TranslateManager::init() {
	if (!instance) instance = new TranslateManager;
}

QString TranslateManager::generateCacheKey(const QString &text, const QString &fromLang, const QString &toLang) const {
	const auto textHash = QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha1).toHex();
	return u"%1_%2_%3"_q.arg(QString::fromLatin1(textHash), fromLang, toLang);
}

QString TranslateManager::generateMessageCacheKey(PeerId peerId,
												  MsgId msgId,
												  const QString &fromLang,
												  const QString &toLang) const {
	return u"%1_%2_%3_%4"_q.arg(peerId.value).arg(msgId.bare).arg(fromLang, toLang);
}

void TranslateManager::insertToCache(const QString &key, const CacheEntry &entry) {
	const auto it = _cacheMap.find(key);
	if (it != _cacheMap.end()) {
		it->second->second = entry;
		_cacheList.splice(_cacheList.begin(), _cacheList, it->second);
		return;
	}

	_cacheList.emplace_front(key, entry);
	_cacheMap[key] = _cacheList.begin();

	if (_cacheList.size() > MAX_CACHE_SIZE) {
		removeLeastRecentlyUsed();
	}
}

std::optional<TranslateManager::CacheEntry> TranslateManager::getFromCache(const QString &key) {
	const auto it = _cacheMap.find(key);
	if (it == _cacheMap.end()) {
		return std::nullopt;
	}

	_cacheList.splice(_cacheList.begin(), _cacheList, it->second);
	return it->second->second;
}

void TranslateManager::removeLeastRecentlyUsed() {
	if (_cacheList.empty()) return;

	const auto &lru = _cacheList.back();
	_cacheMap.erase(lru.first);
	_cacheList.pop_back();
}

} // namespace Ayu::Translator

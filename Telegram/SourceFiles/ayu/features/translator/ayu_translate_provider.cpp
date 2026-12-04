// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/translator/ayu_translate_provider.h"

#include "api/api_text_entities.h"
#include "ayu/features/translator/ayu_translator.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/weak_ptr.h"
#include "boxes/translate_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "lang/lang_keys.h"
#include "lang/translate_provider.h"
#include "main/main_session.h"
#include "ui/layers/show.h"

#include <memory>

namespace {

class AyuTranslateProvider final
	: public Ui::TranslateProvider
	, public base::has_weak_ptr {
public:
	AyuTranslateProvider(
		not_null<Main::Session*> session,
		TranslationProvider provider)
	: _session(session)
	, _provider(provider) {
		if (!Ayu::Translator::TranslateManager::currentInstance()) {
			Ayu::Translator::TranslateManager::init();
		}
	}

	[[nodiscard]] bool supportsMessageId() const override {
		return false;
	}

	void request(
			Ui::TranslateProviderRequest request,
			LanguageId to,
			Fn<void(Ui::TranslateProviderResult)> done) override {
		requestSingle(
			std::move(request),
			to,
			std::move(done));
	}

	void requestBatch(
			std::vector<Ui::TranslateProviderRequest> requests,
			const LanguageId &to,
			Fn<void(int, Ui::TranslateProviderResult)> doneOne,
			Fn<void()> doneAll) override {
		const auto weak = base::make_weak(this);
		doneOne = [weak, doneOne = std::move(doneOne)](
				int index,
				Ui::TranslateProviderResult result) {
			if (weak) {
				doneOne(index, std::move(result));
			}
		};
		doneAll = [weak, doneAll = std::move(doneAll)] {
			if (weak) {
				doneAll();
			}
		};
		if (requests.empty()) {
			doneAll();
			return;
		}
		using Flag = MTPmessages_TranslateText::Flag;
		const auto failAll = [=] {
			if (!weak) {
				return;
			}
			for (auto i = 0; i != requests.size(); ++i) {
				doneOne(i, Ui::TranslateProviderResult{
					.error = Ui::TranslateProviderError::Unknown,
				});
			}
			doneAll();
		};
		const auto manager = Ayu::Translator::TranslateManager::currentInstance();
		if (!manager || to.twoLetterCode().isEmpty()) {
			failAll();
			return;
		}
		const auto doneFromResult = [=, session = _session](
				const MTPmessages_TranslatedText &result) {
			if (!weak) {
				return;
			}
			const auto &list = result.data().vresult().v;
			for (auto i = 0; i != requests.size(); ++i) {
				doneOne(
					i,
					(i < list.size())
						? Ui::TranslateProviderResult{
							.text = Api::ParseTextWithEntities(
								session,
								list[i]),
						}
						: Ui::TranslateProviderResult{
							.error = Ui::TranslateProviderError::Unknown,
						});
			}
			doneAll();
		};
		const auto firstPeer = PeerId(requests.front().peerId);
		const auto peer = (firstPeer != PeerId(0))
			? _session->data().peerLoaded(firstPeer)
			: nullptr;
		const auto inputPeer = peer ? peer->input() : MTP_inputPeerEmpty();
		auto allWithIds = (inputPeer.type() != mtpc_inputPeerEmpty);
		if (allWithIds) {
			for (const auto &request : requests) {
				if ((PeerId(request.peerId) != firstPeer)
					|| (request.msgId == 0)
					|| !_session->data().message(
						firstPeer,
						MsgId(request.msgId))) {
					allWithIds = false;
					break;
				}
			}
		}
		if (allWithIds) {
			auto ids = QVector<MTPint>();
			ids.reserve(requests.size());
			for (const auto &request : requests) {
				ids.push_back(MTP_int(MsgId(request.msgId)));
			}
			manager->request(
				_session,
				MTP_flags(Flag::f_peer | Flag::f_id),
				inputPeer,
				MTP_vector<MTPint>(ids),
				MTPVector<MTPTextWithEntities>(),
				MTP_string(to.twoLetterCode()),
				_provider
			).done(doneFromResult).fail(failAll).send();
			return;
		}
		auto allWithText = true;
		for (const auto &request : requests) {
			if (request.text.text.isEmpty()) {
				allWithText = false;
				break;
			}
		}
		if (allWithText) {
			auto text = QVector<MTPTextWithEntities>();
			text.reserve(requests.size());
			for (const auto &request : requests) {
				text.push_back(MTP_textWithEntities(
					MTP_string(request.text.text),
					Api::EntitiesToMTP(
						_session,
						request.text.entities,
						Api::ConvertOption::SkipLocal)));
			}
			manager->request(
				_session,
				MTP_flags(Flag::f_text),
				MTP_inputPeerEmpty(),
				MTPVector<MTPint>(),
				MTP_vector<MTPTextWithEntities>(text),
				MTP_string(to.twoLetterCode()),
				_provider
			).done(doneFromResult).fail(failAll).send();
			return;
		}
		if (requests.size() == 1) {
			failAll();
			return;
		}
		struct State {
			int remaining = 0;
			Fn<void(int, Ui::TranslateProviderResult)> doneOne;
			Fn<void()> doneAll;
		};
		auto state = std::make_shared<State>(State{
			.remaining = int(requests.size()),
			.doneOne = std::move(doneOne),
			.doneAll = std::move(doneAll),
		});
		for (auto i = 0; i != requests.size(); ++i) {
			requestSingle(
				std::move(requests[i]),
				to,
				[=](Ui::TranslateProviderResult result) mutable {
					state->doneOne(i, std::move(result));
					if (!--state->remaining) {
						state->doneAll();
					}
				});
		}
	}

private:
	void requestSingle(
			Ui::TranslateProviderRequest request,
			LanguageId to,
			Fn<void(Ui::TranslateProviderResult)> done) {
		requestBatch(
			{ std::move(request) },
			to,
			[done = std::move(done)](
					int,
					Ui::TranslateProviderResult result) mutable {
				done(std::move(result));
			},
			[] {});
	}

	const not_null<Main::Session*> _session;
	const TranslationProvider _provider;

};

struct DraftProviderHolder {
	std::unique_ptr<Ui::TranslateProvider> provider;
	bool completed = false;
};

struct SessionDraftState {
	base::flat_set<std::shared_ptr<DraftProviderHolder>> active;
};

[[nodiscard]] auto &SessionDraftStates() {
	static auto states = base::flat_map<
		Main::Session*,
		std::shared_ptr<SessionDraftState>>();
	return states;
}

[[nodiscard]] std::shared_ptr<SessionDraftState> EnsureSessionDraftState(
		not_null<Main::Session*> session) {
	auto &states = SessionDraftStates();
	const auto it = states.find(session.get());
	if (it != states.end()) {
		return it->second;
	}
	auto state = std::make_shared<SessionDraftState>();
	states.emplace(session.get(), state);
	session->lifetime().add([raw = session.get(), state] {
		SessionDraftStates().remove(raw);
		const auto items = base::take(state->active);
		for (const auto &holder : items) {
			holder->completed = true;
			holder->provider.reset();
		}
	});
	return state;
}

} // namespace

namespace Ui {

std::unique_ptr<TranslateProvider> CreateAyuTranslateProvider(
		not_null<Main::Session*> session,
		TranslationProvider provider) {
	return std::make_unique<AyuTranslateProvider>(session, provider);
}

} // namespace Ui

namespace Ayu::Translator {

void ShowTranslateDraftBox(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		TextWithEntities draft,
		Fn<void(TextWithEntities)> apply) {
	if (!show
		|| !show->valid()
		|| draft.text.trimmed().isEmpty()
		|| !apply) {
		return;
	}
	const auto weakSession = base::make_weak(session.get());
	const auto currentTo = Core::App().settings().translateTo();
	const auto triggered = std::make_shared<bool>(false);
	show->showBox(Ui::ChooseTranslateToBox(
		currentTo,
		[
			show,
			weakSession,
			triggered,
			draft = std::move(draft),
			apply = std::move(apply)
		](LanguageId to) mutable {
			if (*triggered) {
				return;
			}
			const auto strongSession = weakSession.get();
			if (!strongSession || !to) {
				return;
			}
			*triggered = true;
			auto holder = std::make_shared<DraftProviderHolder>(
				DraftProviderHolder{
					.provider = Ui::CreateTranslateProvider(strongSession),
				});
			if (!holder->provider) {
				if (show->valid()) {
					show->showToast(
						tr::ayu_TranslateDraftFailed(tr::now));
				}
				return;
			}
			const auto state = EnsureSessionDraftState(strongSession);
			state->active.emplace(holder);
			const auto rawProvider = holder->provider.get();
			rawProvider->request(
				Ui::TranslateProviderRequest{
					.text = std::move(draft),
				},
				to,
				[
					show,
					weakSession,
					state,
					holder,
					apply = std::move(apply)
				](Ui::TranslateProviderResult result) {
					if (holder->completed) {
						return;
					}
					holder->completed = true;
					crl::on_main([state, holder] {
						state->active.remove(holder);
						holder->provider.reset();
					});
					if (!weakSession) {
						return;
					}
					const auto ok = (result.error
							== Ui::TranslateProviderError::None)
						&& result.text.has_value()
						&& !result.text->empty();
					if (ok) {
						apply(std::move(*result.text));
					} else if (show->valid()) {
						show->showToast(
							tr::ayu_TranslateDraftFailed(tr::now));
					}
				});
		}));
}

} // namespace Ayu::Translator

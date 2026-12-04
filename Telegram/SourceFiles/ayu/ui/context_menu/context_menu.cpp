// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/context_menu/context_menu.h"

#include "apiwrap.h"
#include "lang_auto.h"
#include "mainwidget.h"
#include "api/api_chat_participants.h"
#include "api/api_sending.h"
#include "ayu/ayu_settings.h"
#include "ayu/ayu_state.h"
#include "ayu/data/messages_storage.h"
#include "ayu/features/filters/filters_controller.h"
#include "ayu/features/forward/ayu_forward_rich.h"
#include "ayu/ui/context_menu/menu_item_subtext.h"
#include "ayu/ui/message_history/history_section.h"
#include "ayu/ui/settings/filters/edit_filter.h"
#include "ayu/ui/settings/filters/settings_filters_list.h"
#include "ayu/utils/qt_key_modifiers_extended.h"
#include "ayu/utils/telegram_helpers.h"
#include "base/call_delayed.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "boxes/peers/edit_participant_box.h"
#include "boxes/peers/edit_participants_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/file_utilities.h"
#include "core/mime_type.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_forum_topic.h"
#include "data/data_search_controller.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item_components.h"
#include "history/view/history_view_context_menu.h"
#include "history/view/history_view_element.h"
#include "history/view/history_view_schedule_box.h"
#include "main/main_session.h"
#include "main/session/send_as_peers.h"
#include "menu/menu_send.h"
#include "mtproto/mtproto_response.h"
#include "storage/storage_account.h"
#include "styles/style_ayu_icons.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "ui/boxes/confirm_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <array>

namespace AyuUi {

namespace {

Fn<void()> ClearDeletedMessagesHandler(not_null<Window::SessionController*> controller, not_null<PeerData*> peer, ID topicId) {
	return [=] {
		controller->show(Ui::MakeConfirmBox({
			.text = tr::ayu_ClearDeletedMessagesText(tr::now),
			.confirmed = [=](Fn<void()> &&close) {
				auto items = std::vector<not_null<HistoryItem*>>();
				for (const auto &block : peer->owner().history(peer)->blocks) {
					for (const auto &view : block->messages) {
						const auto item = view->data();
						if (item->isDeleted() && (!topicId || (item->topicRootId().bare == topicId))) {
							items.push_back(item);
						}
					}
				}
				AyuMessages::clearDeletedMessages(peer, topicId);
				for (const auto &item : items) {
					item->destroy();
				}
				close();
			},
			.confirmText = tr::ayu_ClearDeletedMessagesActionText(tr::now),
			.cancelText = tr::lng_cancel(),
			.confirmStyle = &st::attentionBoxButton,
		}));
	};
}

void DeleteMyMessagesAfterConfirm(
		not_null<PeerData*> peer,
		TimeId minDate) {
	const auto session = &peer->session();

	if (minDate == 0) {
		if (const auto channel = peer->asChannel()) {
			if (channel->isMegagroup() && channel->canDeleteMessages()) {
				session->api().deleteAllFromParticipant(channel, session->user());
				return;
			}
		}
	}

	auto collected = std::make_shared<std::vector<MsgId>>();

	const auto removeNext = std::make_shared<Fn<void(int)>>();
	const auto requestNext = std::make_shared<Fn<void(MsgId)>>();

	*removeNext = [=](int index)
	{
		if (index >= int(collected->size())) {
			DEBUG_LOG(("Deleted all %1 my messages in this chat").arg(collected->size()));
			[[maybe_unused]] const auto cleanup = base::take(*removeNext);
			return;
		}

		QVector<MTPint> ids;
		ids.reserve(std::min<int>(100, collected->size() - index));
		for (auto i = 0; i < 100 && (index + i) < int(collected->size()); ++i) {
			ids.push_back(MTP_int((*collected)[index + i].bare));
		}

		const auto batch = index / 100 + 1;
		const auto done = [=](const MTPmessages_AffectedMessages &result)
		{
			session->api().applyAffectedMessages(peer, result);
			if (peer->isChannel()) {
				session->data().processMessagesDeleted(peer->id, ids);
			} else {
				session->data().processNonChannelMessagesDeleted(ids);
			}
			const auto deleted = index + ids.size();
			DEBUG_LOG(("Deleted batch %1, total deleted %2/%3").arg(batch).arg(deleted).arg(collected->size()));
			const auto delay = crl::time(500 + base::RandomValue<int>() % 500);
			base::call_delayed(delay, session, [=] { (*removeNext)(deleted); });
		};
		const auto fail = [=](const MTP::Error &error)
		{
			const auto type = error.type();
			DEBUG_LOG(("Delete batch %1 failed: %2").arg(batch).arg(type));

			if (type.startsWith(u"FLOOD_WAIT_"_q)
				|| type.startsWith(u"FLOOD_PREMIUM_WAIT_"_q)) {
				const auto underscore = type.lastIndexOf('_');
				const auto seconds = (underscore >= 0)
					? type.mid(underscore + 1).toInt()
					: 0;
				const auto delay = crl::time(std::max(seconds, 1) * 1000);
				base::call_delayed(delay, session, [=] { (*removeNext)(index); });
				return;
			}

			if (type == u"MESSAGE_DELETE_FORBIDDEN"_q
				|| type == u"MSG_ID_INVALID"_q
				|| type == u"MESSAGE_ID_INVALID"_q) {
				DEBUG_LOG(("Skipping batch %1 (%2 ids)").arg(batch).arg(ids.size()));
				const auto delay = crl::time(500 + base::RandomValue<int>() % 500);
				base::call_delayed(delay, session, [=] { (*removeNext)(index + ids.size()); });
				return;
			}

			DEBUG_LOG(("Stopping deletion, unrecoverable error: %1").arg(type));
			*removeNext = nullptr;
		};

		if (const auto channel = peer->asChannel()) {
			session->api()
				.request(MTPchannels_DeleteMessages(channel->inputChannel(), MTP_vector<MTPint>(ids)))
				.done(done)
				.fail(fail)
				.handleFloodErrors()
				.send();
		} else {
			using Flag = MTPmessages_DeleteMessages::Flag;
			session->api()
				.request(MTPmessages_DeleteMessages(MTP_flags(Flag::f_revoke), MTP_vector<MTPint>(ids)))
				.done(done)
				.fail(fail)
				.handleFloodErrors()
				.send();
		}
	};

	*requestNext = [=](MsgId from)
	{
		using Flag = MTPmessages_Search::Flag;
		auto request = MTPmessages_Search(
			MTP_flags(Flag::f_from_id),
			peer->input(),
			MTP_string(),
			MTP_inputPeerSelf(),
			MTPInputPeer(),
			MTPVector<MTPReaction>(),
			MTP_int(0),
			// top_msg_id
			MTP_inputMessagesFilterEmpty(),
			MTP_int(minDate),
			// min_date
			MTP_int(0),
			// max_date
			MTP_int(from.bare),
			MTP_int(0),
			// add_offset
			MTP_int(100),
			MTP_int(0),
			// max_id
			MTP_int(0),
			// min_id
			MTP_long(0)); // hash

		session->api()
			.request(std::move(request))
			.done([=](const Api::HistoryRequestResult &result)
			{
				auto parsed = Api::ParseHistoryResult(peer, from, Data::LoadDirection::Before, result);
				auto minId = MsgId(0);
				auto batchCount = 0;
				auto reachedCutoff = false;
				for (const auto &id : parsed.messageIds) {
					if (!minId || id < minId) {
						minId = id;
					}
					if (minDate > 0) {
						if (const auto item = peer->owner().message(peer->id, id)) {
							if (item->date() < minDate) {
								reachedCutoff = true;
								continue;
							}
						}
					}
					collected->push_back(id);
					++batchCount;
				}
				DEBUG_LOG(("Batch found %1 my messages, total %2").arg(batchCount).arg(collected->size()));
				if (!reachedCutoff
					&& parsed.messageIds.size() == 100
					&& minId > MsgId(1)
					&& (!from || minId < from)) {
					(*requestNext)(minId);
				} else {
					DEBUG_LOG(("Found %1 my messages in this chat (SEARCH)").arg(collected->size()));
					*requestNext = nullptr;
					(*removeNext)(0);
				}
			})
			.fail([=](const MTP::Error &error) {
				DEBUG_LOG(("History fetch failed: %1").arg(error.type()));
				*requestNext = nullptr;
				*removeNext = nullptr;
			})
			.send();
	};

	(*requestNext)(MsgId(0));
}

void DeleteOwnMessagesCutoffBox(
		not_null<Ui::GenericBox*> box,
		not_null<PeerData*> peer) {
	enum class CutoffOption {
		All = 0,
		Last24h = 1,
		Last7d = 2,
		Last30d = 3,
	};
	struct CutoffChoice {
		CutoffOption option = CutoffOption::All;
		QString label;
	};

	box->setTitle(tr::ayu_DeleteOwnMessagesCutoffTitle());
	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			tr::ayu_DeleteOwnMessagesConfirmation(),
			st::boxLabel));

	const auto group = std::make_shared<Ui::RadiobuttonGroup>(
		int(CutoffOption::All));
	const auto choices = std::array<CutoffChoice, 4>{{
		{ CutoffOption::All, tr::ayu_DeleteOwnMessagesAll(tr::now) },
		{ CutoffOption::Last24h, tr::ayu_DeleteOwnMessagesLast24h(tr::now) },
		{ CutoffOption::Last7d, tr::ayu_DeleteOwnMessagesLast7d(tr::now) },
		{ CutoffOption::Last30d, tr::ayu_DeleteOwnMessagesLast30d(tr::now) },
	}};
	for (auto i = 0; i < int(choices.size()); ++i) {
		const auto topMargin = (i == 0) ? st::boxOptionListPadding.top() : 0;
		box->addRow(
			object_ptr<Ui::Radiobutton>(
				box,
				group,
				int(choices[i].option),
				choices[i].label,
				st::defaultBoxCheckbox),
			style::margins(
				st::boxRowPadding.left(),
				topMargin,
				st::boxRowPadding.right(),
				st::boxOptionListSkip));
	}

	box->addButton(
		tr::lng_box_delete(),
		[=] {
			constexpr auto kDaySeconds = TimeId(86400);
			const auto selected = CutoffOption(group->current());
			const auto span = (selected == CutoffOption::Last24h)
				? kDaySeconds
				: (selected == CutoffOption::Last7d)
				? (7 * kDaySeconds)
				: (selected == CutoffOption::Last30d)
				? (30 * kDaySeconds)
				: TimeId(0);
			const auto minDate = (span > 0)
				? std::max<TimeId>(1, base::unixtime::now() - span)
				: TimeId(0);
			box->closeBox();
			DeleteMyMessagesAfterConfirm(peer, minDate);
		},
		st::attentionBoxButton);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

Fn<void()> DeleteMyMessagesHandler(not_null<Window::SessionController*> controller, not_null<PeerData*> peer) {
	return [=] {
		if (!controller->showFrozenError()) {
			controller->show(Box(DeleteOwnMessagesCutoffBox, peer));
		}
	};
}

void OpenQuickAdminRestrictBox(
		not_null<Window::SessionController*> controller,
		not_null<ChannelData*> channel,
		not_null<UserData*> user,
		bool hasAdminRights,
		bool canEdit,
		ChatRestrictionsInfo rights,
		const QString &rank,
		UserData *by,
		TimeId since) {
	auto box = Box<EditRestrictedBox>(
		channel,
		user,
		hasAdminRights,
		rights,
		rank,
		by,
		since);
	const auto raw = box.data();
	if (canEdit) {
		const auto weak = QPointer<EditRestrictedBox>(raw);
		const auto close = [=] {
			if (weak) {
				weak->closeBox();
			}
		};
		const auto done = [=](ChatRestrictionsInfo) {
			close();
		};
		raw->setSaveCallback(SaveRestrictedCallback(
			controller->uiShow(),
			channel,
			user,
			done,
			close));
	}
	controller->show(std::move(box));
}

[[nodiscard]] bool IsPathInsideDirectory(
		const QString &canonicalFile,
		const QString &dirPath) {
	if (dirPath.isEmpty()) {
		return false;
	}
	const auto canonicalDir = QFileInfo(dirPath).canonicalFilePath();
	if (canonicalDir.isEmpty()) {
		return false;
	}
	const auto prefix = canonicalDir.endsWith(u'/')
		? canonicalDir
		: (canonicalDir + u'/');
#ifdef Q_OS_WIN
	constexpr auto kCase = Qt::CaseInsensitive;
#else // Q_OS_WIN
	constexpr auto kCase = Qt::CaseSensitive;
#endif // Q_OS_WIN
	return canonicalFile.startsWith(prefix, kCase);
}

[[nodiscard]] std::optional<QString> SafeDownloadedFilePath(
		not_null<Main::Session*> session,
		const QString &path) {
	if (path.isEmpty()) {
		return std::nullopt;
	}
	const auto info = QFileInfo(path);
	if (!info.exists() || !info.isFile() || info.isSymLink()) {
		return std::nullopt;
	}
	const auto canonicalFile = info.canonicalFilePath();
	if (canonicalFile.isEmpty()) {
		return std::nullopt;
	}
	if (IsPathInsideDirectory(
			canonicalFile,
			File::DefaultDownloadPath(session))
		|| IsPathInsideDirectory(
			canonicalFile,
			session->local().tempDirectory())) {
		return canonicalFile;
	}
	const auto configured = Core::App().settings().downloadPath();
	if (!configured.isEmpty()
		&& configured != FileDialog::Tmp()
		&& IsPathInsideDirectory(canonicalFile, configured)) {
		return canonicalFile;
	}
	return std::nullopt;
}

}

bool needToShowItem(ContextMenuVisibility state) {
	return state == ContextMenuVisibility::Visible
		|| (state == ContextMenuVisibility::VisibleWithModifier && base::IsExtendedContextMenuModifierPressed());
}

void AddAyuGramActions(PeerData *peerData,
							   Data::Thread *thread,
							   not_null<Window::SessionController*> sessionController,
							   const Window::PeerMenuCallback &addCallback) {
	if (!peerData) {
		return;
	}

	const auto &settings = AyuSettings::getInstance();
	const auto user = peerData->asUser();
	const auto showFilters = settings.filtersEnabled()
		&& (!user || user->isBot());
	const auto saveDeletedMessages = settings.saveDeletedMessages();
	if (!showFilters && !saveDeletedMessages) {
		return;
	}

	const auto topic = peerData->isForum() && thread ? thread->asTopic() : nullptr;
	const auto topicId = topic ? topic->rootId().bare : 0;

	addCallback(Window::PeerMenuCallback::Args{
		.text = u"AyuGram"_q,
		.handler = nullptr,
		.icon = &st::menuIconGroupReactions,
		.fillSubmenu = [=](not_null<Ui::PopupMenu*> menu) {
			const auto addAction = Ui::Menu::CreateAddActionCallback(menu);
			if (showFilters) {
				addAction(
					tr::ayu_ViewFiltersMenuText(tr::now),
					[=]
					{
						sessionController->dialogId = getDialogIdFromPeer(peerData);
						sessionController->showExclude = true;
						sessionController->shadowBan = false;
						sessionController->showSettings(Settings::AyuFiltersList::Id());
					},
					&st::menuIconAddToFolder);
			}
			const auto filteredToggleShown = FiltersController::filteredMessagesShown(peerData);
			if (filteredToggleShown) {
				addAction(
					*filteredToggleShown
						? tr::ayu_HideFilteredMessagesMenuText(tr::now)
						: tr::ayu_ShowFilteredMessagesMenuText(tr::now),
					[=]
					{
						FiltersController::toggleFilteredMessagesShown(peerData);
					},
					*filteredToggleShown
						? &st::menuIconCaptionHide
						: &st::menuIconCaptionShow);
			}
			if (saveDeletedMessages) {
				addAction(
					tr::ayu_ViewDeletedMenuText(tr::now),
					[=]
					{
						if (const auto window = sessionController->session().tryResolveWindow()) {
							window->showSection(std::make_shared<MessageHistory::SectionMemento>(
								peerData,
								nullptr,
								topicId));
						}
					},
					&st::menuIconArchive);
				if (showFilters || filteredToggleShown.value_or(false)) addAction({ .isSeparator = true });
				addAction({
					.text = tr::ayu_ClearDeletedMenuText(tr::now),
					.handler = ClearDeletedMessagesHandler(sessionController, peerData, topicId),
					.icon = &st::menuIconClearAttention,
					.isAttention = true,
				});
			}
		},
	});
}

void AddJumpToBeginningAction(PeerData *peerData,
							  Data::Thread *thread,
							  not_null<Window::SessionController*> sessionController,
							  const Window::PeerMenuCallback &addCallback) {
	const auto user = peerData->asUser();
	const auto group = peerData->isChat() ? peerData->asChat() : nullptr;
	const auto chat = peerData->isMegagroup()
						  ? peerData->asMegagroup()
						  : peerData->isChannel()
								? peerData->asChannel()
								: nullptr;
	const auto topic = peerData->isForum() ? thread->asTopic() : nullptr;
	if (!user && !group && !chat && !topic) {
		return;
	}
	if (topic && topic->creating()) {
		return;
	}

	const auto controller = sessionController;
	const auto jumpToDate = [=](auto history, auto callback)
	{
		const auto weak = base::make_weak(controller);
		controller->session().api().resolveJumpToDate(
			history,
			QDate(2013, 8, 1),
			[=](not_null<PeerData*> peer, MsgId id)
			{
				if (weak.get()) {
					// API returns 0 if message "Channel created" (ID: 1) was deleted, which scrolls to the bottom
					if (id.bare == 0) {
						id = MsgId(2);
					}
					callback(peer, id);
				}
			});
	};

	const auto showPeerHistory = [=](auto peer, MsgId id)
	{
		controller->showPeerHistory(
			peer,
			Window::SectionShow::Way::Forward,
			id);
	};

	const auto showTopic = [=](auto topic, MsgId id)
	{
		controller->showTopic(
			topic,
			id,
			Window::SectionShow::Way::Forward);
	};

	addCallback(
		tr::ayu_JumpToBeginning(tr::now),
		[=]
		{
			if (user) {
				jumpToDate(controller->session().data().history(user), showPeerHistory);
			} else if (group && !chat) {
				jumpToDate(controller->session().data().history(group), showPeerHistory);
			} else if (chat && !topic) {
				if (!chat->migrateFrom() && chat->availableMinId() == 1) {
					showPeerHistory(chat, 1);
				} else {
					jumpToDate(controller->session().data().history(chat), showPeerHistory);
				}
			} else if (topic) {
				if (topic->isGeneral()) {
					showTopic(topic, 1);
				} else {
					jumpToDate(
						topic,
						[=](not_null<PeerData*>, MsgId id)
						{
							showTopic(topic, id);
						});
				}
			}
		},
		&st::ayuToBeginningMenuIcon);
}

void AddOpenChannelAction(PeerData *peerData,
						  not_null<Window::SessionController*> sessionController,
						  const Window::PeerMenuCallback &addCallback) {
	if (!peerData || !peerData->isMegagroup()) {
		return;
	}

	const auto chat = peerData->asMegagroup()->discussionLink();
	if (!chat) {
		return;
	}

	addCallback(
		tr::lng_context_open_channel(tr::now),
		[=]
		{
			sessionController->showPeerHistory(chat, Window::SectionShow::Way::Forward);
		},
		&st::menuIconChannel);
}

void AddShadowBanAction(PeerData *peerData,
						const Window::PeerMenuCallback &addCallback) {
	const auto &settings = AyuSettings::getInstance();
	if (!peerData || !(peerData->isUser() || peerData->isBroadcast()) || !settings.filtersEnabled()) {
		return;
	}

	if (const auto user = peerData->asUser()) {
		if (user->isSelf()) {
			return;
		}
	}

	const auto realId = getDialogIdFromPeer(peerData);
	const auto shadowBanned = AyuSettings::getInstance().isShadowBanned(realId);
	const auto toggleShadowBan = [=]
	{
		if (shadowBanned) {
			AyuSettings::getInstance().removeShadowBan(realId);
		} else {
			AyuSettings::getInstance().addShadowBan(realId);
		}
	};

	addCallback({
		.text = (shadowBanned
					 ? tr::ayu_FiltersQuickUnshadowBan(tr::now)
					 : tr::ayu_FiltersQuickShadowBan(tr::now)),
		.handler = toggleShadowBan,
		.icon = shadowBanned ? &st::menuIconShowInChat : &st::menuIconStealth,
	});
}

void AddDeleteOwnMessagesAction(PeerData *peerData,
								Data::ForumTopic *topic,
								not_null<Window::SessionController*> sessionController,
								const Window::PeerMenuCallback &addCallback) {
	if (topic) {
		return;
	}
	if (const auto chat = peerData->asChat()) {
		if (!chat->amIn()) {
			return;
		}
	} else if (const auto channel = peerData->asChannel()) {
		if (!channel->isMegagroup() || !channel->amIn()) {
			return;
		}
	} else {
		return;
	}
	addCallback(
		tr::ayu_DeleteOwnMessages(tr::now),
		DeleteMyMessagesHandler(sessionController, peerData),
		&st::menuIconTTL);
}

void AddQuickAdminAction(
		not_null<Window::SessionController*> sessionController,
		PeerData *groupPeer,
		not_null<PeerData*> peer,
		const Window::PeerMenuCallback &addCallback) {
	if (!AyuSettings::getInstance().quickAdminOnAvatarRightClick()
		|| !groupPeer
		|| peer->isSelf()) {
		return;
	}
	const auto channel = groupPeer->asChannel();
	const auto user = peer->asUser();
	if (!channel
		|| !user
		|| !channel->isMegagroup()
		|| !channel->canBanMembers()
		|| !channel->canRestrictParticipant(user)) {
		return;
	}
	addCallback(
		tr::ayu_QuickAdminActions(tr::now),
		[=] {
			if (sessionController->showFrozenError()) {
				return;
			}
			channel->session().api().request(MTPchannels_GetParticipant(
				channel->inputChannel(),
				user->input()
			)).done(crl::guard(sessionController, [=](
					const MTPchannels_ChannelParticipant &result) {
				result.match([&](
						const MTPDchannels_channelParticipant &data) {
					channel->owner().processUsers(data.vusers());
					channel->owner().processChats(data.vchats());
					const auto participant = Api::ChatParticipant(
						data.vparticipant(),
						channel);
					const auto hasAdminRights = participant.isCreatorOrAdmin();
					const auto canEdit = channel->canBanMembers()
						&& !participant.isCreator()
						&& (!hasAdminRights || participant.canBeEdited());
					const auto by = participant.by()
						? channel->owner().userLoaded(participant.by())
						: nullptr;
					OpenQuickAdminRestrictBox(
						sessionController,
						channel,
						user,
						hasAdminRights,
						canEdit,
						participant.restrictions(),
						participant.rank(),
						by,
						participant.restrictedSince());
				});
			})).fail(crl::guard(sessionController, [=](
					const MTP::Error &error) {
				if (error.type() == u"USER_NOT_PARTICIPANT"_q) {
					OpenQuickAdminRestrictBox(
						sessionController,
						channel,
						user,
						false,
						channel->canBanMembers(),
						ChatRestrictionsInfo(),
						QString(),
						nullptr,
						0);
					return;
				}
				MTP::ShowErrorFallback(sessionController->uiShow(), error);
			})).send();
		},
		&st::menuIconPermissions);
}

void AddHistoryAction(not_null<Ui::PopupMenu*> menu, HistoryItem *item) {
	if (item->hideEditedBadge()) {
		return;
	}

	const auto edited = item->Get<HistoryMessageEdited>();
	if (!edited) {
		return;
	}

	const auto has = AyuMessages::hasRevisions(item);
	if (!has) {
		return;
	}

	menu->addAction(
		tr::ayu_EditsHistoryMenuText(tr::now),
		[=]
		{
			if (const auto window = item->history()->session().tryResolveWindow()) {
				window->showSection(
					std::make_shared<MessageHistory::SectionMemento>(item->history()->peer, item, 0));
			}
		},
		&st::ayuEditsHistoryIcon);
}

void AddHideMessageAction(not_null<Ui::PopupMenu*> menu, HistoryItem *item) {
	const auto &settings = AyuSettings::getInstance();
	if (!needToShowItem(settings.showHideMessageInContextMenu())) {
		return;
	}

	if (item->history()->peer->isSelf()) {
		return;
	}

	const auto history = item->history();
	const auto owner = &history->owner();
	menu->addAction(
		tr::ayu_ContextHideMessage(tr::now),
		[=]()
		{
			const auto ids = owner->itemOrItsGroup(item);
			for (const auto &fullId : ids) {
				if (const auto current = owner->message(fullId)) {
					AyuState::hide(current);
					current->destroy();
				}
			}
			history->requestChatListMessage();
		},
		&st::menuIconClear);
}

void AddUserMessagesAction(not_null<Ui::PopupMenu*> menu, HistoryItem *item) {
	const auto &settings = AyuSettings::getInstance();
	if (!needToShowItem(settings.showUserMessagesInContextMenu())) {
		return;
	}

	if (!item->isHistoryEntry()) {
		return;
	}

	if (item->history()->peer->isChat() || item->history()->peer->isMegagroup()) {
		menu->addAction(
			tr::ayu_UserMessagesMenuText(tr::now),
			[=]
			{
				if (const auto controller = item->history()->session().tryResolveWindow()) {
					const auto peer = item->history()->peer;
					const auto key = (peer && !peer->isUser())
										 ? item->topic()
											   ? Dialogs::Key{item->topic()}
											   : Dialogs::Key{item->history()}
										 : Dialogs::Key{item->history()};
					controller->searchInChat(key, item->from());
				}
			},
			&st::menuIconTTL);
	}
}

void AddMessageDetailsAction(not_null<Ui::PopupMenu*> menu, HistoryItem *item) {
	const auto &settings = AyuSettings::getInstance();
	if (!needToShowItem(settings.showMessageDetailsInContextMenu())) {
		return;
	}

	if (item->isLocal()) {
		return;
	}

	const auto view = item->mainView();
	const auto forwarded = item->Get<HistoryMessageForwarded>();
	const auto views = item->Get<HistoryMessageViews>();
	const auto media = item->media();

	const auto isSticker = media && media->document() && media->document()->sticker();

	const auto emojiPacks = HistoryView::CollectEmojiPacks(item, HistoryView::EmojiPacksSource::Message);
	auto containsSingleCustomEmojiPack = emojiPacks.size() == 1;
	if (!containsSingleCustomEmojiPack && emojiPacks.size() > 1) {
		const auto author = emojiPacks.front().id >> 32;
		auto sameAuthor = true;
		for (const auto &pack : emojiPacks) {
			if (pack.id >> 32 != author) {
				sameAuthor = false;
				break;
			}
		}

		containsSingleCustomEmojiPack = sameAuthor;
	}

	const auto isForwarded = forwarded && !forwarded->story && forwarded->psaType.isEmpty();

	const auto messageId = QString::number(item->id.bare);
	const auto messageDate = base::unixtime::parse(item->date());
	const auto messageEditDate = base::unixtime::parse(view ? view->displayedEditDate() : TimeId(0));

	const auto messageForwardedDate =
		isForwarded && forwarded
			? base::unixtime::parse(forwarded->originalDate)
			: QDateTime();

	const auto
		messageViews = item->hasViews() && item->viewsCount() > 0 ? QString::number(item->viewsCount()) : QString();
	const auto messageForwards = views && views->forwardsCount > 0 ? QString::number(views->forwardsCount) : QString();

	const auto mediaSize = media ? getMediaSize(item) : QString();
	const auto mediaMime = media ? getMediaMime(item) : QString();
	// todo: bitrate (?)
	const auto mediaName = media ? getMediaName(item) : QString();
	const auto mediaResolution = media ? getMediaResolution(item) : QString();
	const auto mediaDC = media ? getMediaDC(item) : QString();

	const auto hasAnyPostField =
		!messageViews.isEmpty() ||
		!messageForwards.isEmpty();

	const auto hasAnyMediaField =
		!mediaSize.isEmpty() ||
		!mediaMime.isEmpty() ||
		!mediaName.isEmpty() ||
		!mediaResolution.isEmpty() ||
		!mediaDC.isEmpty();

	const auto callback = Ui::Menu::CreateAddActionCallback(menu);

	callback(Window::PeerMenuCallback::Args{
		.text = tr::ayu_MessageDetailsPC(tr::now),
		.handler = nullptr,
		.icon = &st::menuIconInfo,
		.fillSubmenu = [&](not_null<Ui::PopupMenu*> menu2)
		{
			if (hasAnyPostField) {
				if (!messageViews.isEmpty()) {
					menu2->addAction(Ui::ContextActionWithSubText(
						menu2->menu(),
						st::menuIconShowInChat,
						tr::ayu_MessageDetailsViewsPC(tr::now),
						messageViews
					));
				}

				if (!messageForwards.isEmpty()) {
					menu2->addAction(Ui::ContextActionWithSubText(
						menu2->menu(),
						st::menuIconViewReplies,
						tr::ayu_MessageDetailsSharesPC(tr::now),
						messageForwards
					));
				}

				menu2->addSeparator();
			}

			menu2->addAction(Ui::ContextActionWithSubText(
				menu2->menu(),
				st::menuIconInfo,
				QString("ID"),
				messageId
			));

			menu2->addAction(Ui::ContextActionWithSubText(
				menu2->menu(),
				st::menuIconSchedule,
				tr::ayu_MessageDetailsDatePC(tr::now),
				formatDateTime(messageDate)
			));

			if (view && view->displayedEditDate()) {
				menu2->addAction(Ui::ContextActionWithSubText(
					menu2->menu(),
					st::menuIconEdit,
					tr::ayu_MessageDetailsEditedDatePC(tr::now),
					formatDateTime(messageEditDate)
				));
			}

			if (isForwarded) {
				menu2->addAction(Ui::ContextActionWithSubText(
					menu2->menu(),
					st::menuIconTTL,
					tr::ayu_MessageDetailsForwardedDatePC(tr::now),
					formatDateTime(messageForwardedDate)
				));
			}

			if (media && hasAnyMediaField) {
				menu2->addSeparator();

				if (!mediaSize.isEmpty()) {
					menu2->addAction(Ui::ContextActionWithSubText(
						menu2->menu(),
						st::menuIconDownload,
						tr::ayu_MessageDetailsFileSizePC(tr::now),
						mediaSize
					));
				}

				if (!mediaMime.isEmpty()) {
					const auto mime = Core::MimeTypeForName(mediaMime);

					menu2->addAction(Ui::ContextActionWithSubText(
						menu2->menu(),
						st::menuIconShowAll,
						tr::ayu_MessageDetailsMimeTypePC(tr::now),
						mime.name()
					));
				}

				if (!mediaName.isEmpty()) {
					auto const shortified = mediaName.length() > 20 ? "…" + mediaName.right(20) : mediaName;

					menu2->addAction(Ui::ContextActionWithSubText(
						menu2->menu(),
						st::ayuEditsHistoryIcon,
						tr::ayu_MessageDetailsFileNamePC(tr::now),
						shortified,
						[=]
						{
							QGuiApplication::clipboard()->setText(mediaName);
						}
					));
				}

				if (!mediaResolution.isEmpty()) {
					menu2->addAction(Ui::ContextActionWithSubText(
						menu2->menu(),
						st::menuIconStats,
						tr::ayu_MessageDetailsResolutionPC(tr::now),
						mediaResolution
					));
				}

				if (!mediaDC.isEmpty()) {
					menu2->addAction(Ui::ContextActionWithSubText(
						menu2->menu(),
						st::menuIconBoosts,
						tr::ayu_MessageDetailsDatacenterPC(tr::now),
						mediaDC
					));
				}

				if (isSticker) {
					const auto authorId = getUserIdFromPackId(media->document()->sticker()->set.id);

					if (authorId != 0) {
						menu2->addAction(Ui::ContextActionStickerAuthor(
							menu2->menu(),
							&item->history()->session(),
							authorId
						));
					}
				}
			}

			if (containsSingleCustomEmojiPack) {
				const auto authorId = getUserIdFromPackId(emojiPacks.front().id);

				if (authorId != 0) {
					menu2->addAction(Ui::ContextActionStickerAuthor(
						menu2->menu(),
						&item->history()->session(),
						authorId
					));
				}
			}
		},
	});
}

void AddRepeatMessageAction(not_null<Ui::PopupMenu*> menu, HistoryItem *item, HistoryView::Context context) {
	const auto &settings = AyuSettings::getInstance();
	if (!needToShowItem(settings.showRepeatMessageInContextMenu())) {
		return;
	}

	if (!item || !item->isHistoryEntry() || item->isService() || item->isLocal() || !item->allowsForward() || item->id <= 0) {
		return;
	}

	const auto history = item->history();
	const auto peer = history->peer;
	if (!peer->isUser() && !peer->isChat() && !peer->isMegagroup() && !peer->isGigagroup()) {
		return;
	}

	const auto itemId = item->fullId();
	const auto session = &history->session();

	menu->addAction(
		tr::ayu_RepeatMessage(tr::now),
		[=]
		{
			const auto sendAs = (peer->isUser() || peer->isChat() || history->peer->isMonoforum())
				? nullptr
				: session->sendAsPeers().resolveChosen(peer).get();

			const auto inRepliesView = (context == HistoryView::Context::Replies);
			const auto currentItem = history->owner().message(itemId);
			if (!currentItem || !currentItem->allowsForward()
				|| currentItem->forbidsSaving()) {
				return;
			}
			const auto replyTo = currentItem->replyTo();
			const auto hasReply = replyTo.messageId.msg != 0;
			const auto shiftPressed = base::IsShiftPressed();
			const auto useNoQuote = shiftPressed || (inRepliesView && !history->peer->isForum());
			const auto preserveReply = inRepliesView ? hasReply : (hasReply && shiftPressed);

			auto action = Api::SendAction(
				history,
				Api::SendOptions{ .sendAs = sendAs });
			if (history->peer->amMonoforumAdmin()) {
				action.replyTo.monoforumPeerId = currentItem->sublistPeerId();
			}
			action.clearDraft = false;

			applyGhostScheduling(session, action.options);

			if (currentItem->topic()) {
				action.replyTo.topicRootId = currentItem->topicRootId();
			}

			if (preserveReply) {
				action.replyTo.messageId = replyTo.messageId;
			}

			if (useNoQuote) {
				if (currentItem->richPage() && session->premium()) {
					if (preserveReply) {
						crl::async([=] {
							AyuForward::forwardRichMessage(session, itemId, action);
						});
					} else {
						const auto forwardDraft = Data::ForwardDraft{
							.ids = MessageIdsList{ itemId },
							.options = Data::ForwardOptions::NoSenderNames,
						};
						auto resolvedDraft = history->resolveForwardDraft(forwardDraft);
						session->api().forwardMessages(
							std::move(resolvedDraft),
							action,
							[] {});
					}
				} else {
					auto message = ApiWrap::MessageToSend(action);
					const auto media = currentItem->media();
					if (!currentItem->originalText().text.isEmpty()) {
						message.textWithTags = {
							currentItem->originalText().text,
							TextUtilities::ConvertEntitiesToTextTags(
								currentItem->originalText().entities),
						};
					}
					if (media) {
						if (const auto photo = media->photo()) {
							Api::SendExistingPhoto(std::move(message), photo);
						} else if (const auto document = media->document()) {
							Api::SendExistingDocument(std::move(message), document);
						}
					} else {
						session->api().sendMessage(std::move(message));
					}
				}
			} else {
				const auto forwardDraft = Data::ForwardDraft{
					.ids = MessageIdsList{ itemId },
					.options = Data::ForwardOptions::PreserveInfo,
				};
				auto resolvedDraft = history->resolveForwardDraft(forwardDraft);

				session->api().forwardMessages(
					std::move(resolvedDraft),
					action,
					[] {});
			}
		},
		&st::ayuRepeatMenuIcon);
}

void AddReadUntilAction(not_null<Ui::PopupMenu*> menu, HistoryItem *item) {
	const auto group = item->history()->owner().groups().find(item);
	const auto readItem = group ? group->items.back().get() : item;
	if (!readItem->isHistoryEntry()
		|| readItem->isLocal()
		|| readItem->out()
		|| readItem->isDeleted()
		|| readItem->history()->peer->isSelf()) {
		return;
	}

	const auto &ghost = AyuSettings::ghost(&readItem->history()->session());
	if (ghost.sendReadMessages()) {
		return;
	}

	menu->addAction(
		tr::ayu_ReadUntilMenuText(tr::now),
		[=]
		{
			readHistory(readItem);
			const auto media = readItem->media();
			if (media
				&& media->ttlSeconds() <= 0
				&& !readItem->out()) {
				const auto ids = MTP_vector<MTPint>(1, MTP_int(readItem->id));
				if (const auto channel = readItem->history()->peer->asChannel()) {
					readItem->history()->session().api().request(
						MTPchannels_ReadMessageContents(
						channel->inputChannel(),
						ids)).send();
				} else {
					readItem->history()->session().api().request(
						MTPmessages_ReadMessageContents(ids)
					).done([=](const MTPmessages_AffectedMessages &result)
					{
						readItem->history()->session().api()
							.applyAffectedMessages(
							readItem->history()->peer,
							result);
					}).send();
				}
				readItem->markContentsRead();
			}
		},
		&st::menuIconShowInChat);
}

void AddBurnAction(not_null<Ui::PopupMenu*> menu, HistoryItem *item) {
	if (!item->media() || item->media()->ttlSeconds() <= 0 || item->out() ||
		!item->hasUnreadMediaFlag()) {
		return;
	}

	menu->addAction(
		tr::ayu_ExpireMediaContextMenuText(tr::now),
		[=]
		{
			const auto ids = MTP_vector<MTPint>(1, MTP_int(item->id));

			item->history()->session().api().request(MTPmessages_ReadMessageContents(
					ids
				)).done([=](const MTPmessages_AffectedMessages &result)
				{
					item->history()->session().api().applyAffectedMessages(
						item->history()->peer,
						result);
					item->markContentsRead();
				}).send();
		},
		&st::menuIconTTLAny);
}

void AddCreateFilterAction(not_null<Ui::PopupMenu*> menu,
						   not_null<Window::SessionController*> controller,
						   HistoryItem *item,
						   const QString &selectedText) {
	const auto &settings = AyuSettings::getInstance();
	if (!needToShowItem(settings.showAddFilterInContextMenu()) || !settings.filtersEnabled()) {
		return;
	}

	if (!item || selectedText.isEmpty()) {
		return;
	}

	menu->addAction(
		tr::ayu_RegexFilterQuickAdd(tr::now),
		[=]
		{
			RegexFilter filter;
			filter.text = selectedText.toStdString();
			filter.enabled = true;
			filter.caseInsensitive = true;
			filter.reversed = false;

			controller->show(Settings::RegexEditBox(&filter, {}, getDialogIdFromPeer(item->history()->peer), true));
		},
		&st::menuIconAddToFolder);
}

void AddSetReminderAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	const auto &settings = AyuSettings::getInstance();
	if (!needToShowItem(settings.showReminderInContextMenu())
		|| !item
		|| !item->isRegular()
		|| !item->allowsForward()) {
		return;
	}
	const auto owner = &item->history()->owner();
	const auto session = &item->history()->session();
	auto ids = MessageIdsList();
	for (const auto &fullId : owner->itemOrItsGroup(item)) {
		if (const auto current = owner->message(fullId)) {
			if (current->allowsForward()) {
				ids.push_back(fullId);
			}
		}
	}
	if (ids.empty()) {
		return;
	}
	menu->addAction(
		tr::ayu_ContextSetReminder(tr::now),
		[=] {
			if (controller->showFrozenError()) {
				return;
			}
			const auto self = session->user();
			const auto details = SendMenu::Details{
				.type = SendMenu::Type::Reminder,
				.barePeerId = self->id.value,
				.effectAllowed = false,
			};
			const auto submit = [=](Api::SendOptions options) {
				const auto selfHistory = owner->history(self);
				auto draft = selfHistory->resolveForwardDraft({
					.ids = ids,
					.options = Data::ForwardOptions::PreserveInfo,
				});
				if (draft.items.empty()) {
					return;
				}
				auto action = Api::SendAction(selfHistory, options);
				action.clearDraft = false;
				action.generateLocal = false;
				session->api().forwardMessages(
					std::move(draft),
					action,
					crl::guard(controller, [=] {
						controller->showToast(tr::lng_reminder_scheduled_in(
							tr::now,
							lt_link,
							tr::lng_saved_messages(tr::now)));
					}));
			};
			controller->show(HistoryView::PrepareScheduleBox(
				controller,
				controller->uiShow(),
				details,
				submit));
		},
		&st::menuIconSchedule);
}

void AddDeleteDownloadedAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	const auto &settings = AyuSettings::getInstance();
	if (!needToShowItem(settings.showDeleteDownloadedInContextMenu())
		|| !item) {
		return;
	}
	const auto owner = &item->history()->owner();
	const auto session = &item->history()->session();
	struct Target {
		FullMsgId itemId;
		DocumentId documentId = 0;
	};
	auto targets = std::vector<Target>();
	auto seen = base::flat_set<DocumentId>();
	for (const auto &fullId : owner->itemOrItsGroup(item)) {
		const auto current = owner->message(fullId);
		const auto media = current ? current->media() : nullptr;
		const auto document = media ? media->document() : nullptr;
		if (!document || !seen.emplace(document->id).second) {
			continue;
		}
		const auto path = document->filepath(true);
		if (path.isEmpty()) {
			continue;
		}
		const auto &loc = document->location(false);
		const auto enabled = loc.accessEnable();
		const auto disableGuard = gsl::finally([&] {
			if (enabled) {
				loc.accessDisable();
			}
		});
		if (SafeDownloadedFilePath(session, path)) {
			targets.push_back({ fullId, document->id });
		}
	}
	if (targets.empty()) {
		return;
	}
	menu->addAction(
		tr::ayu_ContextDeleteDownloaded(tr::now),
		[=] {
			auto deletedAny = false;
			for (const auto &target : targets) {
				const auto document = owner->document(target.documentId);
				auto removed = false;
				{
					const auto path = document->filepath(true);
					if (path.isEmpty()) {
						continue;
					}
					const auto &loc = document->location(false);
					const auto enabled = loc.accessEnable();
					const auto disableGuard = gsl::finally([&] {
						if (enabled) {
							loc.accessDisable();
						}
					});
					if (const auto safePath = SafeDownloadedFilePath(
							session,
							path)) {
						removed = QFile::remove(*safePath);
					}
				}
				if (removed) {
					deletedAny = true;
					session->local().removeFileLocation(document->mediaKey());
					[[maybe_unused]] const auto &refreshed
						= document->location(true);
					owner->requestDocumentViewRepaint(document);
					if (const auto current = owner->message(target.itemId)) {
						owner->requestItemRepaint(current);
					}
				}
			}
			if (deletedAny) {
				controller->showToast(
					tr::ayu_DeleteDownloadedSuccess(tr::now));
			}
		},
		&st::menuIconDelete);
}

} // namespace AyuUi

// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/data/ayu_database.h"

#include "ayu/data/entities.h"
#ifdef _MSC_VER
// AyuGram stores UTF-8 strings and does not use the deprecated wide adapter.
#define SQLITE_ORM_OMITS_CODECVT
#endif
#include "ayu/libs/sqlite/sqlite_orm.h"
#include "base/unixtime.h"

#include <array>
#include <mutex>
#include <system_error>
#include <utility>
#include <vector>

using namespace sqlite_orm;

std::mutex databaseMutex;

auto storage = make_storage(
	"./tdata/ayudata.db",
	make_table<SchemaVersion>(
		"SchemaVersion",
		make_column("id", &SchemaVersion::id, primary_key()),
		make_column("version", &SchemaVersion::version)
	),
	make_index("idx_deleted_message_userId_dialogId_topicId_messageId",
			   column<DeletedMessage>(&DeletedMessage::userId),
			   column<DeletedMessage>(&DeletedMessage::dialogId),
			   column<DeletedMessage>(&DeletedMessage::topicId),
			   column<DeletedMessage>(&DeletedMessage::messageId)),
	make_index("idx_deleted_message_userId_dialogId_messageId",
			   column<DeletedMessage>(&DeletedMessage::userId),
			   column<DeletedMessage>(&DeletedMessage::dialogId),
			   column<DeletedMessage>(&DeletedMessage::messageId)),
	make_index("idx_edited_message_userId_dialogId_messageId",
			   column<EditedMessage>(&EditedMessage::userId),
			   column<EditedMessage>(&EditedMessage::dialogId),
			   column<EditedMessage>(&EditedMessage::messageId)),
	make_index("idx_regex_filter_dialogId",
			   column<RegexFilter>(&RegexFilter::dialogId)),
	make_index("idx_regex_exclusion_dialogId_filterId",
			   column<RegexFilterGlobalExclusion>(&RegexFilterGlobalExclusion::dialogId),
			   column<RegexFilterGlobalExclusion>(&RegexFilterGlobalExclusion::filterId)),
	make_index("idx_regex_exclusion_filterId",
			   column<RegexFilterGlobalExclusion>(&RegexFilterGlobalExclusion::filterId)),
	make_table<DeletedMessage>(
		"DeletedMessage",
		make_column("fakeId", &DeletedMessage::fakeId, primary_key().autoincrement()),
		make_column("userId", &DeletedMessage::userId),
		make_column("dialogId", &DeletedMessage::dialogId),
		make_column("groupedId", &DeletedMessage::groupedId),
		make_column("peerId", &DeletedMessage::peerId),
		make_column("fromId", &DeletedMessage::fromId),
		make_column("topicId", &DeletedMessage::topicId),
		make_column("messageId", &DeletedMessage::messageId),
		make_column("date", &DeletedMessage::date),
		make_column("flags", &DeletedMessage::flags),
		make_column("editDate", &DeletedMessage::editDate),
		make_column("views", &DeletedMessage::views),
		make_column("fwdFlags", &DeletedMessage::fwdFlags),
		make_column("fwdFromId", &DeletedMessage::fwdFromId),
		make_column("fwdName", &DeletedMessage::fwdName),
		make_column("fwdDate", &DeletedMessage::fwdDate),
		make_column("fwdPostAuthor", &DeletedMessage::fwdPostAuthor),
		make_column("replyFlags", &DeletedMessage::replyFlags),
		make_column("replyMessageId", &DeletedMessage::replyMessageId),
		make_column("replyPeerId", &DeletedMessage::replyPeerId),
		make_column("replyTopId", &DeletedMessage::replyTopId),
		make_column("replyForumTopic", &DeletedMessage::replyForumTopic),
		make_column("replySerialized", &DeletedMessage::replySerialized),
		make_column("entityCreateDate", &DeletedMessage::entityCreateDate),
		make_column("text", &DeletedMessage::text),
		make_column("textEntities", &DeletedMessage::textEntities),
		make_column("mediaPath", &DeletedMessage::mediaPath),
		make_column("hqThumbPath", &DeletedMessage::hqThumbPath),
		make_column("documentType", &DeletedMessage::documentType),
		make_column("documentSerialized", &DeletedMessage::documentSerialized),
		make_column("thumbsSerialized", &DeletedMessage::thumbsSerialized),
		make_column("documentAttributesSerialized", &DeletedMessage::documentAttributesSerialized),
		make_column("mimeType", &DeletedMessage::mimeType)
	),
	make_table<EditedMessage>(
		"EditedMessage",
		make_column("fakeId", &EditedMessage::fakeId, primary_key().autoincrement()),
		make_column("userId", &EditedMessage::userId),
		make_column("dialogId", &EditedMessage::dialogId),
		make_column("groupedId", &EditedMessage::groupedId),
		make_column("peerId", &EditedMessage::peerId),
		make_column("fromId", &EditedMessage::fromId),
		make_column("topicId", &EditedMessage::topicId),
		make_column("messageId", &EditedMessage::messageId),
		make_column("date", &EditedMessage::date),
		make_column("flags", &EditedMessage::flags),
		make_column("editDate", &EditedMessage::editDate),
		make_column("views", &EditedMessage::views),
		make_column("fwdFlags", &EditedMessage::fwdFlags),
		make_column("fwdFromId", &EditedMessage::fwdFromId),
		make_column("fwdName", &EditedMessage::fwdName),
		make_column("fwdDate", &EditedMessage::fwdDate),
		make_column("fwdPostAuthor", &EditedMessage::fwdPostAuthor),
		make_column("replyFlags", &EditedMessage::replyFlags),
		make_column("replyMessageId", &EditedMessage::replyMessageId),
		make_column("replyPeerId", &EditedMessage::replyPeerId),
		make_column("replyTopId", &EditedMessage::replyTopId),
		make_column("replyForumTopic", &EditedMessage::replyForumTopic),
		make_column("replySerialized", &EditedMessage::replySerialized),
		make_column("entityCreateDate", &EditedMessage::entityCreateDate),
		make_column("text", &EditedMessage::text),
		make_column("textEntities", &EditedMessage::textEntities),
		make_column("mediaPath", &EditedMessage::mediaPath),
		make_column("hqThumbPath", &EditedMessage::hqThumbPath),
		make_column("documentType", &EditedMessage::documentType),
		make_column("documentSerialized", &EditedMessage::documentSerialized),
		make_column("thumbsSerialized", &EditedMessage::thumbsSerialized),
		make_column("documentAttributesSerialized", &EditedMessage::documentAttributesSerialized),
		make_column("mimeType", &EditedMessage::mimeType)
	),
	make_table<DeletedDialog>(
		"DeletedDialog",
		make_column("fakeId", &DeletedDialog::fakeId, primary_key().autoincrement()),
		make_column("userId", &DeletedDialog::userId),
		make_column("dialogId", &DeletedDialog::dialogId),
		make_column("peerId", &DeletedDialog::peerId),
		make_column("folderId", &DeletedDialog::folderId),
		make_column("topMessage", &DeletedDialog::topMessage),
		make_column("lastMessageDate", &DeletedDialog::lastMessageDate),
		make_column("flags", &DeletedDialog::flags),
		make_column("entityCreateDate", &DeletedDialog::entityCreateDate)
	),
	make_table<RegexFilter>(
		"RegexFilter",
		make_column("id", &RegexFilter::id, primary_key()),
		make_column("text", &RegexFilter::text),
		make_column("enabled", &RegexFilter::enabled),
		make_column("reversed", &RegexFilter::reversed),
		make_column("caseInsensitive", &RegexFilter::caseInsensitive),
		make_column("dialogId", &RegexFilter::dialogId)
	),
	make_table<RegexFilterGlobalExclusion>(
		"RegexFilterGlobalExclusion",
		make_column("fakeId", &RegexFilterGlobalExclusion::fakeId, primary_key().autoincrement()),
		make_column("dialogId", &RegexFilterGlobalExclusion::dialogId),
		make_column("filterId", &RegexFilterGlobalExclusion::filterId)
	),
	make_table<SpyMessageRead>(
		"SpyMessageRead",
		make_column("fakeId", &SpyMessageRead::fakeId, primary_key().autoincrement()),
		make_column("userId", &SpyMessageRead::userId),
		make_column("dialogId", &SpyMessageRead::dialogId),
		make_column("messageId", &SpyMessageRead::messageId),
		make_column("entityCreateDate", &SpyMessageRead::entityCreateDate)
	),
	make_table<SpyMessageContentsRead>(
		"SpyMessageContentsRead",
		make_column("fakeId", &SpyMessageContentsRead::fakeId, primary_key().autoincrement()),
		make_column("userId", &SpyMessageContentsRead::userId),
		make_column("dialogId", &SpyMessageContentsRead::dialogId),
		make_column("messageId", &SpyMessageContentsRead::messageId),
		make_column("entityCreateDate", &SpyMessageContentsRead::entityCreateDate)
	)
);

namespace AyuMigrations {

void migrateToV1(decltype(storage) &storage) {
	// drop RegexFilter table as we've added primary_key()
	try {
		storage.drop_table_if_exists("RegexFilter");
		LOG(("Migration to V1 successful."));
	} catch (const std::exception &ex) {
		LOG(("Migration to V1 failed: %1").arg(ex.what()));
	}
}

}

namespace {

constexpr int kLatestMigrationVersion = 1;
constexpr int kSchemaIndexRevision = 1;
constexpr int kFastSchemaVersion = kLatestMigrationVersion * 100 + kSchemaIndexRevision;
static_assert(
	kFastSchemaVersion > kLatestMigrationVersion,
	"kFastSchemaVersion must advance whenever migrations or schema indexes change");

void configureConnection(sqlite3 *db) {
	sqlite3_busy_timeout(db, 5000);
	sqlite3_exec(db, "PRAGMA journal_mode = WAL;", nullptr, nullptr, nullptr);
	sqlite3_exec(db, "PRAGMA synchronous = NORMAL;", nullptr, nullptr, nullptr);
	sqlite3_exec(db, "PRAGMA temp_store = MEMORY;", nullptr, nullptr, nullptr);
	sqlite3_exec(db, "PRAGMA cache_size = -16000;", nullptr, nullptr, nullptr);
}

template <typename Callback>
void runInTransaction(decltype(storage) &db, Callback &&callback) {
	db.begin_transaction();
	try {
		callback();
		db.commit();
	} catch (...) {
		try {
			db.rollback();
		} catch (...) {
		}
		throw;
	}
}

[[nodiscard]] bool shouldRecoverDatabase(const std::exception &ex) {
	const auto *sysErr = dynamic_cast<const std::system_error*>(&ex);
	if (!sysErr) {
		return false;
	}
	const auto &code = sysErr->code();
	if (code.category() != sqlite_orm::get_sqlite_error_category()) {
		return false;
	}
	switch (code.value() & 0xFF) {
	case SQLITE_CORRUPT:
	case SQLITE_NOTADB:
	case SQLITE_FORMAT:
		return true;
	default:
		return false;
	}
}

void writeFastSchemaVersion(decltype(storage) &db) {
	try {
		db.pragma.user_version(kFastSchemaVersion);
	} catch (const std::exception &ex) {
		LOG(("Failed to update database user_version: %1").arg(ex.what()));
	}
}

bool runMigrations(decltype(storage) &storage) {
	const std::map<int, Fn<void(decltype(storage) &)>> migrations = {
		{1, AyuMigrations::migrateToV1},
	};

	int currentVersion = 0;
	try {
		if (auto versionRow = storage.get_pointer<SchemaVersion>(1)) {
			currentVersion = versionRow->version;
		} else {
			storage.insert(SchemaVersion{1, 0});
		}
	} catch (...) {
		LOG(("No SchemaVersion, assuming 0"));
		storage.insert(SchemaVersion{1, 0});
	}

	if (currentVersion >= kLatestMigrationVersion) {
		LOG(("Database is ok"));
		return false;
	}

	LOG(("Database version: %1. Latest version: %2.").arg(currentVersion).arg(kLatestMigrationVersion));

	auto applied = false;
	for (int v = currentVersion + 1; v <= kLatestMigrationVersion; ++v) {
		if (migrations.contains(v)) {
			try {
				LOG(("Migration for version: %1").arg(v));
				runInTransaction(storage, [&] {
					migrations.at(v)(storage);
					storage.update_all(
						set(c(&SchemaVersion::version) = v),
						where(c(&SchemaVersion::id) == 1));
				});
				applied = true;
				LOG(("Applied migration for version: %1.").arg(v));
			} catch (...) {
				LOG(("Failed to apply migration for version: %1.").arg(v));
				throw;
			}
		}
	}
	return applied;
}

enum class MoveResult {
	Moved,
	Restored,
	SplitFailed,
};

bool databaseUnavailable = false;

[[nodiscard]] MoveResult moveCurrentDatabase() {
	const auto time = base::unixtime::now();
	auto baseBackup = u"./tdata/ayudata_%1"_q.arg(time);
	auto attempt = 0;
	while (QFile::exists(baseBackup + u".db"_q)
		|| QFile::exists(baseBackup + u".db-wal"_q)
		|| QFile::exists(baseBackup + u".db-shm"_q)) {
		++attempt;
		baseBackup = u"./tdata/ayudata_%1_%2"_q.arg(time).arg(attempt);
	}

	const std::array<std::pair<QString, QString>, 3> files = {{
		{ u"./tdata/ayudata.db"_q, baseBackup + u".db"_q },
		{ u"./tdata/ayudata.db-wal"_q, baseBackup + u".db-wal"_q },
		{ u"./tdata/ayudata.db-shm"_q, baseBackup + u".db-shm"_q },
	}};

	std::vector<std::pair<QString, QString>> moved;
	moved.reserve(files.size());
	for (const auto &[source, target] : files) {
		if (!QFile::exists(source)) {
			continue;
		}
		if (!QFile::rename(source, target)) {
			LOG(("Failed to move database file %1 to %2").arg(source, target));
			auto restored = true;
			for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
				if (!QFile::rename(it->second, it->first)) {
					LOG(("Failed to restore database file %1 to %2").arg(
						it->second,
						it->first));
					restored = false;
				}
			}
			return restored ? MoveResult::Restored : MoveResult::SplitFailed;
		}
		moved.emplace_back(source, target);
	}
	return MoveResult::Moved;
}

} // namespace

namespace AyuDatabase {

void initialize() {
	std::lock_guard lock(databaseMutex);
	databaseUnavailable = false;
	storage.on_open = configureConnection;
	auto schemaSynced = false;
	try {
		if (storage.pragma.user_version() != kFastSchemaVersion) {
			storage.sync_schema(true);

			if (runMigrations(storage)) {
				storage.sync_schema(true);
			}

			schemaSynced = true;
		}
	} catch (const std::exception &ex) {
		LOG(("Database initialization failed: %1").arg(ex.what()));
		if (shouldRecoverDatabase(ex)) {
			if (storage.is_opened()) {
				LOG(("Skipping database recovery while connection is still open"));
			} else {
				const auto moveResult = moveCurrentDatabase();
				if (moveResult == MoveResult::SplitFailed) {
					databaseUnavailable = true;
					LOG(("Database files could not be restored after failed recovery; disabling database access"));
					return;
				} else if (moveResult == MoveResult::Moved) {
					try {
						storage.sync_schema(true);
						if (!storage.get_pointer<SchemaVersion>(1)) {
							storage.insert(SchemaVersion{1, kLatestMigrationVersion});
						}
						schemaSynced = true;
					} catch (const std::exception &recoveryEx) {
						LOG(("Database recovery failed: %1").arg(recoveryEx.what()));
					}
				}
			}
		}
	}

	if (schemaSynced) {
		writeFastSchemaVersion(storage);
	}

	try {
		storage.open_forever();
	} catch (const std::exception &ex) {
		LOG(("Failed to keep database open: %1").arg(ex.what()));
	}
}

void addEditedMessage(const EditedMessage &message) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		runInTransaction(storage, [&] {
			storage.insert(message);
		});
	} catch (std::exception &ex) {
		LOG(("Failed to save edited message for some reason: %1").arg(ex.what()));
	}
}

std::vector<EditedMessage> getEditedMessages(ID userId, ID dialogId, ID messageId, ID minId, ID maxId, int totalLimit) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return {};
	}
	try {
		const auto run = [&](auto &&cond) {
			return storage.get_all<EditedMessage>(
				where(std::forward<decltype(cond)>(cond)),
				order_by(column<EditedMessage>(&EditedMessage::fakeId)).desc(),
				limit(totalLimit)
			);
		};
		const auto base = column<EditedMessage>(&EditedMessage::userId) == userId
			and column<EditedMessage>(&EditedMessage::dialogId) == dialogId
			and column<EditedMessage>(&EditedMessage::messageId) == messageId;
		if (minId != 0 && maxId != 0) {
			return run(base
				and column<EditedMessage>(&EditedMessage::fakeId) > minId
				and column<EditedMessage>(&EditedMessage::fakeId) < maxId);
		} else if (minId != 0) {
			return run(base and column<EditedMessage>(&EditedMessage::fakeId) > minId);
		} else if (maxId != 0) {
			return run(base and column<EditedMessage>(&EditedMessage::fakeId) < maxId);
		}
		return run(base);
	} catch (std::exception &ex) {
		LOG(("Failed to get edited messages: %1").arg(ex.what()));
		return {};
	}
}

bool hasRevisions(ID userId, ID dialogId, ID messageId) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return false;
	}
	try {
		return !storage.select(
			columns(column<EditedMessage>(&EditedMessage::messageId)),
			where(
				column<EditedMessage>(&EditedMessage::userId) == userId and
				column<EditedMessage>(&EditedMessage::dialogId) == dialogId and
				column<EditedMessage>(&EditedMessage::messageId) == messageId
			),
			limit(1)
		).empty();
	} catch (std::exception &ex) {
		LOG(("Failed to check if message has revisions: %1").arg(ex.what()));
		return false;
	}
}

void addDeletedMessage(const DeletedMessage &message) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		runInTransaction(storage, [&] {
			storage.insert(message);
		});
	} catch (std::exception &ex) {
		LOG(("Failed to save edited message for some reason: %1").arg(ex.what()));
	}
}

std::vector<DeletedMessage> getDeletedMessages(ID userId, ID dialogId, ID topicId, ID minId, ID maxId, int totalLimit, const std::string &searchQuery) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return {};
	}
	try {
		const auto key = column<DeletedMessage>(&DeletedMessage::fakeId);
		const auto user = column<DeletedMessage>(&DeletedMessage::userId);
		const auto dialog = column<DeletedMessage>(&DeletedMessage::dialogId);
		const auto topic = column<DeletedMessage>(&DeletedMessage::topicId);
		const auto message = column<DeletedMessage>(&DeletedMessage::messageId);
		const auto order = multi_order_by(
			order_by(message).desc(),
			order_by(key).desc());

		std::string pattern;
		if (!searchQuery.empty()) {
			std::string escaped;
			escaped.reserve(searchQuery.size());
			for (const auto c : searchQuery) {
				if (c == '%' || c == '_' || c == '\\') {
					escaped += '\\';
				}
				escaped += c;
			}
			pattern = "%" + escaped + "%";
		}

		const auto runWithSearch = [&](auto &&cond) {
			if (pattern.empty()) {
				const auto page = select(
					key,
					where(std::forward<decltype(cond)>(cond)),
					order,
					limit(totalLimit));
				return storage.get_all<DeletedMessage>(
					where(in(key, page)),
					order);
			}
			return storage.get_all<DeletedMessage>(
				where(std::forward<decltype(cond)>(cond)
					and like(column<DeletedMessage>(&DeletedMessage::text), pattern, "\\")),
				order,
				limit(totalLimit));
		};

		const auto runWithRange = [&](auto &&base) {
			if (minId != 0 && maxId != 0) {
				return runWithSearch(base and message > minId and message < maxId);
			} else if (minId != 0) {
				return runWithSearch(base and message > minId);
			} else if (maxId != 0) {
				return runWithSearch(base and message < maxId);
			}
			return runWithSearch(base);
		};

		const auto base = user == userId and dialog == dialogId;
		if (topicId != 0) {
			return runWithRange(base and topic == topicId);
		}
		return runWithRange(base);
	} catch (std::exception &ex) {
		LOG(("Failed to get deleted messages: %1").arg(ex.what()));
		return {};
	}
}

bool hasDeletedMessages(ID userId, ID dialogId, ID topicId) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return false;
	}
	try {
		const auto base = column<DeletedMessage>(&DeletedMessage::userId) == userId
			and column<DeletedMessage>(&DeletedMessage::dialogId) == dialogId;
		if (topicId != 0) {
			return !storage.select(
				columns(column<DeletedMessage>(&DeletedMessage::dialogId)),
				where(base and column<DeletedMessage>(&DeletedMessage::topicId) == topicId),
				limit(1)
			).empty();
		}
		return !storage.select(
			columns(column<DeletedMessage>(&DeletedMessage::dialogId)),
			where(base),
			limit(1)
		).empty();
	} catch (std::exception &ex) {
		LOG(("Failed to check if dialog has deleted message: %1").arg(ex.what()));
		return false;
	}
}

void removeDeletedMessage(ID userId, ID dialogId, ID messageId) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		storage.remove_all<DeletedMessage>(
			where(
				column<DeletedMessage>(&DeletedMessage::userId) == userId and
				column<DeletedMessage>(&DeletedMessage::dialogId) == dialogId and
				column<DeletedMessage>(&DeletedMessage::messageId) == messageId
			)
		);
	} catch (std::exception &ex) {
		LOG(("Failed to remove deleted message: %1").arg(ex.what()));
	}
}

void clearDeletedMessages(ID userId, ID dialogId, ID topicId) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		const auto base = column<DeletedMessage>(&DeletedMessage::userId) == userId
			and column<DeletedMessage>(&DeletedMessage::dialogId) == dialogId;
		if (topicId != 0) {
			storage.remove_all<DeletedMessage>(
				where(base and column<DeletedMessage>(&DeletedMessage::topicId) == topicId)
			);
		} else {
			storage.remove_all<DeletedMessage>(where(base));
		}
	} catch (std::exception &) {
	}
}

template<typename T>
std::vector<T> getAllT() {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return {};
	}
	try {
		return storage.get_all<T>();
	} catch (std::exception &ex) {
		LOG(("Failed to get all: %1").arg(ex.what()));
		return {};
	}
}

std::vector<RegexFilter> getAllRegexFilters() {
	return getAllT<RegexFilter>();
}

std::vector<RegexFilterGlobalExclusion> getAllFiltersExclusions() {
	return getAllT<RegexFilterGlobalExclusion>();
}

std::vector<RegexFilter> getExcludedByDialogId(ID dialogId) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return {};
	}
	try {
		return storage.get_all<RegexFilter>(
			where(in(&RegexFilter::id,
					 storage.select(columns(&RegexFilterGlobalExclusion::filterId),
									where(is_equal(&RegexFilterGlobalExclusion::dialogId, dialogId))
					 )
			))
		);
	} catch (std::exception &ex) {
		LOG(("Failed to get excluded by dialog id: %1").arg(ex.what()));
		return {};
	}
}

int getCount() {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return 0;
	}
	try {
		return storage.count<RegexFilter>();
	} catch (std::exception &ex) {
		LOG(("Failed to get count: %1").arg(ex.what()));
		return 0;
	}
}

RegexFilter getById(std::vector<char> id) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return {};
	}
	try {
		return storage.get<RegexFilter>(
			where(column<RegexFilter>(&RegexFilter::id) == std::move(id))
		);
	} catch (std::exception &ex) {
		LOG(("Failed to get filters by id: %1").arg(ex.what()));
		return {};
	}
}

std::vector<RegexFilter> getShared() {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return {};
	}
	try {
		return storage.get_all<RegexFilter>(
			where(is_null(column<RegexFilter>(&RegexFilter::dialogId)))
		);
	} catch (std::exception &ex) {
		LOG(("Failed to get shared filters: %1").arg(ex.what()));
		return {};
	}
}

std::vector<RegexFilter> getByDialogId(ID dialogId) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return {};
	}
	try {
		return storage.get_all<RegexFilter>(
			where(column<RegexFilter>(&RegexFilter::dialogId) == dialogId)
		);
	} catch (std::exception &ex) {
		LOG(("Failed to get filters by dialog id: %1").arg(ex.what()));
		return {};
	}
}

void addRegexFilter(const RegexFilter &filter) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		runInTransaction(storage, [&] {
			storage.replace(filter); // we're using replace as we set std::vector<char> as primary key
		});
	} catch (std::exception &ex) {
		LOG(("Failed to save regex filter for some reason: %1").arg(ex.what()));
	}
}

void addRegexExclusion(const RegexFilterGlobalExclusion &exclusion) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		runInTransaction(storage, [&] {
			storage.insert(exclusion);
		});
	} catch (std::exception &ex) {
		LOG(("Failed to save regex filter exclusion for some reason: %1").arg(ex.what()));
	}
}

void updateRegexFilter(const RegexFilter &filter) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		storage.update_all(
			set(
				c(&RegexFilter::text) = filter.text,
				c(&RegexFilter::enabled) = filter.enabled,
				c(&RegexFilter::reversed) = filter.reversed,
				c(&RegexFilter::caseInsensitive) = filter.caseInsensitive,
				c(&RegexFilter::dialogId) = filter.dialogId
			),
			where(c(&RegexFilter::id) == filter.id)
		);
	} catch (std::exception &ex) {
		LOG(("Failed to update regex filter for some reason: %1").arg(ex.what()));
	}
}

void deleteFilter(const std::vector<char> &id) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		storage.remove_all<RegexFilter>(
			where(column<RegexFilter>(&RegexFilter::id) == id)
		);
	} catch (std::exception &ex) {
		LOG(("Failed to delete regex filter for some reason: %1").arg(ex.what()));
	}
}

void deleteExclusionsByFilterId(const std::vector<char> &id) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		storage.remove_all<RegexFilterGlobalExclusion>(
			where(column<RegexFilterGlobalExclusion>(&RegexFilterGlobalExclusion::filterId) == id)
		);
	} catch (std::exception &ex) {
		LOG(("Failed to delete regex filter exclusion by filter id for some reason: %1").arg(ex.what()));
	}
}

void deleteExclusion(ID dialogId, std::vector<char> filterId) {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		storage.remove_all<RegexFilterGlobalExclusion>(
			where(column<RegexFilterGlobalExclusion>(&RegexFilterGlobalExclusion::filterId) == filterId and
				column<RegexFilterGlobalExclusion>(&RegexFilterGlobalExclusion::dialogId) == dialogId
			)
		);
	} catch (std::exception &ex) {
		LOG(("Failed to delete regex filter exclusion for some reason: %1").arg(ex.what()));
	}
}

void deleteAllFilters() {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		storage.remove_all<RegexFilter>();
	} catch (std::exception &ex) {
		LOG(("Failed to delete all regex filter for some reason: %1").arg(ex.what()));
	}
}

void deleteAllExclusions() {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return;
	}
	try {
		storage.remove_all<RegexFilterGlobalExclusion>();
	} catch (std::exception &ex) {
		LOG(("Failed to delete all regex filter exclusions for some reason: %1").arg(ex.what()));
	}
}

bool hasFilters() {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return false;
	}
	try {
		return !storage.select(
			columns(column<RegexFilter>(&RegexFilter::id)),
			limit(1)
		).empty();
	} catch (std::exception &ex) {
		LOG(("Failed to check if there's any filters: %1").arg(ex.what()));
		return false;
	}
}

bool hasPerDialogFilters() {
	std::lock_guard lock(databaseMutex);
	if (databaseUnavailable) {
		return false;
	}
	try {
		return
			!storage.select(
				columns(column<RegexFilter>(&RegexFilter::id)),
				where(is_not_null(column<RegexFilter>(&RegexFilter::dialogId))),
				limit(1)
			).empty() ||
			!storage.select(
				columns(column<RegexFilterGlobalExclusion>(&RegexFilterGlobalExclusion::fakeId)),
				limit(1)
			).empty();
	} catch (std::exception &ex) {
		LOG(("Failed to check if there's any filters: %1").arg(ex.what()));
		return false;
	}
}

}

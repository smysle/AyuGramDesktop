// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ayu_secrets.h"

#include "ayu/libs/json.hpp"
#include "ayu/libs/json_ext.hpp"
#include "settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileDevice>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>

namespace AyuSecrets {
namespace {

using json = nlohmann::json;

struct SecretStore {
	QString llmApiKeys;
	QString deepLApiKey;
};

SecretStore store;
bool secretsLoaded = false;

[[nodiscard]] QString getSecretsPath() {
	return cWorkingDir() + u"tdata/ayu_secrets.json"_q;
}

} // namespace

void load() {
	secretsLoaded = true;
	QFile file(getSecretsPath());
	if (!file.exists()) {
		store = SecretStore{};
		return;
	}
	if (!file.open(QIODevice::ReadOnly)) {
		LOG(("AyuSecrets: failed to open secrets file"));
		return;
	}
	try {
		const auto raw = file.readAll();
		file.close();
		const auto parsed = json::parse(raw.begin(), raw.end());
		if (!parsed.is_object()) {
			return;
		}
		SecretStore loaded;
		loaded.llmApiKeys = parsed.value("llmApiKeys", QString()).trimmed();
		loaded.deepLApiKey = parsed.value("deepLApiKey", QString()).trimmed();
		store = std::move(loaded);
	} catch (...) {
		LOG(("AyuSecrets: failed to parse secrets file"));
	}
}

void ensureLoaded() {
	if (!secretsLoaded) {
		load();
	}
}

void save() {
	const auto path = getSecretsPath();
	QDir().mkpath(QFileInfo(path).absolutePath());

	const auto payload = json{
		{"llmApiKeys", store.llmApiKeys},
		{"deepLApiKey", store.deepLApiKey},
	}.dump(4);

	QSaveFile file(path);
	if (file.open(QIODevice::WriteOnly)) {
		file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
		const auto written = file.write(payload.data(), qint64(payload.size()));
		if (written == qint64(payload.size()) && file.commit()) {
			if (!QFile::setPermissions(
					path,
					QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
				LOG(("AyuSecrets: failed to restrict secrets file permissions"));
			}
			return;
		}
		file.cancelWriting();
	}
	LOG(("AyuSecrets: failed to save secrets file"));
}

void finish() {
	store = SecretStore{};
	secretsLoaded = false;
}

QString llmApiKeys() {
	ensureLoaded();
	return store.llmApiKeys;
}

void setLlmApiKeys(const QString &val) {
	ensureLoaded();
	const auto trimmed = val.trimmed();
	if (store.llmApiKeys == trimmed) {
		return;
	}
	store.llmApiKeys = trimmed;
	save();
}

QString deepLApiKey() {
	ensureLoaded();
	return store.deepLApiKey;
}

void setDeepLApiKey(const QString &val) {
	ensureLoaded();
	const auto trimmed = val.trimmed();
	if (store.deepLApiKey == trimmed) {
		return;
	}
	store.deepLApiKey = trimmed;
	save();
}

QString redactSecret(const QString &value) {
	return value.trimmed().isEmpty() ? QString() : u"[redacted]"_q;
}

} // namespace AyuSecrets

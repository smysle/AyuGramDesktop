// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include <QtCore/QString>

namespace AyuSecrets {

void load();
void ensureLoaded();
void save();
void finish();

[[nodiscard]] QString llmApiKeys();
void setLlmApiKeys(const QString &val);

[[nodiscard]] QString deepLApiKey();
void setDeepLApiKey(const QString &val);

[[nodiscard]] QString redactSecret(const QString &value);

} // namespace AyuSecrets

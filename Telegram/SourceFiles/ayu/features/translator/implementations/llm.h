// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/features/translator/implementations/base.h"
#include "ayu/ayu_settings.h"

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtNetwork/QNetworkAccessManager>
#include <atomic>
#include <vector>

namespace Ayu::Translator {

class LlmTranslator final : public MultiThreadTranslator {
	Q_OBJECT

public:
	struct RequestConfig {
		LlmApiFormat apiFormat = LlmApiFormat::OpenAiChat;
		QString apiUrl;
		QString model;
		QString apiKeys;
		QString systemPrompt;
		double temperature = 0.3;
	};

	static LlmTranslator &instance();

	[[nodiscard]] int getMaxRetries() const override {
		return 4;
	}

	[[nodiscard]] QSet<QString> supportedLanguages() const override;

	[[nodiscard]] QPointer<QNetworkReply> startSingleTranslation(
		const MultiThreadArgs &args) override;

	void fetchModels(
		const RequestConfig &config,
		Fn<void(std::vector<QString>)> onSuccess,
		Fn<void(QString)> onFail);

	void testConnection(
		const RequestConfig &config,
		Fn<void(QString)> onSuccess,
		Fn<void(QString)> onFail);

private:
	explicit LlmTranslator(QObject *parent = nullptr);

	[[nodiscard]] static RequestConfig CurrentConfig();
	[[nodiscard]] QString pickNextKey(const QString &rawKeys);
	QPointer<QNetworkReply> sendTranslationRequest(
		const RequestConfig &config,
		const MultiThreadArgs &args,
		Fn<void(QString)> onDetailedFail);

	QNetworkAccessManager _nam;
	std::atomic<size_t> _keyIndex{ 0 };

};

} // namespace Ayu::Translator

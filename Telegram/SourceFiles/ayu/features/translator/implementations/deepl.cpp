// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/translator/implementations/deepl.h"

#include "ayu/features/translator/html_parser.h"
#include "ayu/ayu_secrets.h"
#include "ayu/ayu_settings.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <array>

namespace Ayu::Translator {
namespace {

constexpr auto kDeepLTimeoutMs = 15000;
constexpr auto kMaxDeepLResponseBytes = qint64(4 * 1024 * 1024);

struct LangMapping {
	const char *input = nullptr;
	const char *output = nullptr;
};

[[nodiscard]] QString NormalizeLangCode(const QString &lang) {
	auto normalized = lang.trimmed().toLower();
	normalized.replace(QChar('_'), QChar('-'));
	return normalized;
}

[[nodiscard]] QString SanitizeHeaderToken(QString value) {
	value.remove(QChar('\r'));
	value.remove(QChar('\n'));
	return value.trimmed();
}

[[nodiscard]] QString MapDeepLTargetLang(const QString &lang) {
	const auto normalized = NormalizeLangCode(lang);
	if (normalized.isEmpty()) {
		return QString();
	}

	constexpr auto kTargetMappings = std::array{
		LangMapping{ "zh-hans", "ZH-HANS" },
		LangMapping{ "zh-cn", "ZH-HANS" },
		LangMapping{ "zh-sg", "ZH-HANS" },
		LangMapping{ "zh", "ZH-HANS" },
		LangMapping{ "zh-hant", "ZH-HANT" },
		LangMapping{ "zh-tw", "ZH-HANT" },
		LangMapping{ "zh-hk", "ZH-HANT" },
		LangMapping{ "zh-mo", "ZH-HANT" },
		LangMapping{ "en", "EN" },
		LangMapping{ "en-us", "EN-US" },
		LangMapping{ "en-gb", "EN-GB" },
		LangMapping{ "en-uk", "EN-GB" },
		LangMapping{ "pt", "PT" },
		LangMapping{ "pt-br", "PT-BR" },
		LangMapping{ "pt-pt", "PT-PT" },
		LangMapping{ "es-419", "ES-419" },
		LangMapping{ "no", "NB" },
		LangMapping{ "nb", "NB" },
		LangMapping{ "iw", "HE" },
		LangMapping{ "he", "HE" },
		LangMapping{ "in", "ID" },
		LangMapping{ "id", "ID" },
	};
	for (const auto &entry : kTargetMappings) {
		if (normalized == QLatin1String(entry.input)) {
			return QString::fromLatin1(entry.output);
		}
	}

	const auto dash = normalized.indexOf(QChar('-'));
	const auto base = (dash > 0) ? normalized.left(dash) : normalized;
	return base.toUpper();
}

[[nodiscard]] QString MapDeepLSourceLang(const QString &lang) {
	const auto normalized = NormalizeLangCode(lang);
	if (normalized.isEmpty() || (normalized == u"auto"_q)) {
		return QString();
	}

	const auto dash = normalized.indexOf(QChar('-'));
	const auto base = (dash > 0) ? normalized.left(dash) : normalized;

	constexpr auto kSourceMappings = std::array{
		LangMapping{ "no", "NB" },
		LangMapping{ "nb", "NB" },
		LangMapping{ "iw", "HE" },
		LangMapping{ "he", "HE" },
		LangMapping{ "in", "ID" },
		LangMapping{ "id", "ID" },
	};
	for (const auto &entry : kSourceMappings) {
		if (base == QLatin1String(entry.input)) {
			return QString::fromLatin1(entry.output);
		}
	}

	return base.toUpper();
}

[[nodiscard]] bool SupportsDeepLFormality(const QString &mappedTargetLang) {
	constexpr auto kSupported = std::array{
		"DE",
		"FR",
		"IT",
		"ES",
		"NL",
		"PL",
		"PT",
		"PT-BR",
		"PT-PT",
		"JA",
		"RU",
	};
	for (const auto code : kSupported) {
		if (mappedTargetLang == QLatin1String(code)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] QString FormalityValue(DeepLFormality formality) {
	switch (formality) {
	case DeepLFormality::More:
		return u"prefer_more"_q;
	case DeepLFormality::Less:
		return u"prefer_less"_q;
	case DeepLFormality::Default:
		break;
	}
	return QString();
}

[[nodiscard]] bool IsValidHttpUrl(const QUrl &url) {
	if (!url.isValid() || url.host().isEmpty()) {
		return false;
	}
	const auto scheme = url.scheme().toLower();
	return (scheme == u"http"_q) || (scheme == u"https"_q);
}

[[nodiscard]] QString ParseDeepLResponse(
		const QByteArray &body,
		bool isDeepLx) {
	auto parseError = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(body, &parseError);
	if ((parseError.error != QJsonParseError::NoError)
		|| !doc.isObject()) {
		return QString();
	}
	const auto obj = doc.object();

	if (isDeepLx) {
		const auto codeVal = obj.value(u"code"_q);
		if (codeVal.isDouble() && (codeVal.toInt() != 200)) {
			return QString();
		}
		const auto dataVal = obj.value(u"data"_q);
		if (dataVal.isString()) {
			return dataVal.toString();
		}
	}

	const auto translationsVal = obj.value(u"translations"_q);
	if (translationsVal.isArray()) {
		const auto translations = translationsVal.toArray();
		if (!translations.isEmpty()
			&& translations.at(0).isObject()) {
			const auto first = translations.at(0).toObject();
			const auto textVal = first.value(u"text"_q);
			if (textVal.isString()) {
				return textVal.toString();
			}
		}
	}

	if (isDeepLx) {
		const auto textVal = obj.value(u"text"_q);
		if (textVal.isString()) {
			return textVal.toString();
		}
	}

	return QString();
}

} // namespace

DeepLTranslator &DeepLTranslator::instance() {
	static DeepLTranslator inst;
	return inst;
}

DeepLTranslator::DeepLTranslator(QObject *parent)
: MultiThreadTranslator(parent) {
}

QSet<QString> DeepLTranslator::supportedLanguages() const {
	return {};
}

QPointer<QNetworkReply> DeepLTranslator::startSingleTranslation(
		const MultiThreadArgs &args) {
	const auto &text = args.parsedData.text;
	const auto &fromLang = args.parsedData.fromLang;
	const auto &toLang = args.parsedData.toLang;
	const auto onSuccess = args.onSuccess;
	const auto onFail = args.onFail;

	const auto targetLang = MapDeepLTargetLang(toLang);
	if (text.empty() || targetLang.isEmpty()) {
		if (onFail) {
			onFail();
		}
		return nullptr;
	}

	const auto &settings = AyuSettings::getInstance();
	const auto mode = settings.deepLMode();
	const auto isDeepLx = (mode == DeepLMode::DeepLX);
	const auto apiKey = SanitizeHeaderToken(AyuSecrets::deepLApiKey());
	const auto sourceLang = MapDeepLSourceLang(fromLang);

	auto url = QUrl();
	if (mode == DeepLMode::Free) {
		url = QUrl(u"https://api-free.deepl.com/v2/translate"_q);
	} else if (mode == DeepLMode::Pro) {
		url = QUrl(u"https://api.deepl.com/v2/translate"_q);
	} else {
		url = QUrl(settings.deepLxCustomApi().trimmed());
	}

	if (!IsValidHttpUrl(url) || (!isDeepLx && apiKey.isEmpty())) {
		if (onFail) {
			onFail();
		}
		return nullptr;
	}

	const auto encoded = Html::encodeForTranslation(
		text,
		isDeepLx
			? Html::MarkupFormat::Plain
			: Html::MarkupFormat::Html);

	auto payload = QJsonObject();
	if (isDeepLx) {
		payload.insert(u"text"_q, encoded.encoded);
		payload.insert(
			u"source_lang"_q,
			sourceLang.isEmpty() ? u"auto"_q : sourceLang);
		payload.insert(u"target_lang"_q, targetLang);
	} else {
		auto textsArray = QJsonArray();
		textsArray.append(encoded.encoded);
		payload.insert(u"text"_q, textsArray);
		payload.insert(u"target_lang"_q, targetLang);
		payload.insert(u"tag_handling"_q, u"html"_q);
		payload.insert(u"preserve_formatting"_q, true);
		if (!sourceLang.isEmpty()) {
			payload.insert(u"source_lang"_q, sourceLang);
		}
		const auto formality = settings.deepLFormality();
		if ((formality != DeepLFormality::Default)
			&& SupportsDeepLFormality(targetLang)) {
			const auto formalityStr = FormalityValue(formality);
			if (!formalityStr.isEmpty()) {
				payload.insert(u"formality"_q, formalityStr);
			}
		}
	}

	const auto body = QJsonDocument(payload).toJson(
		QJsonDocument::Compact);

	auto req = QNetworkRequest(url);
	req.setHeader(
		QNetworkRequest::UserAgentHeader,
		randomDesktopUserAgent());
	req.setHeader(
		QNetworkRequest::ContentTypeHeader,
		u"application/json"_q);
	req.setRawHeader(
		QByteArrayLiteral("Accept"),
		QByteArrayLiteral("application/json"));
	if (!apiKey.isEmpty()) {
		const auto authPrefix = isDeepLx
			? u"Bearer "_q
			: u"DeepL-Auth-Key "_q;
		req.setRawHeader(
			QByteArrayLiteral("Authorization"),
			(authPrefix + apiKey).toUtf8());
	}

	applyAppProxy(_nam);
	QPointer<QNetworkReply> reply = _nam.post(req, body);

	QObject::connect(
		reply,
		&QNetworkReply::downloadProgress,
		reply,
		[reply](qint64 received, qint64 total) {
			if (reply
				&& ((received > kMaxDeepLResponseBytes)
					|| (total > kMaxDeepLResponseBytes))) {
				reply->abort();
			}
		});

	const auto timer = new QTimer(reply);
	timer->setSingleShot(true);
	timer->setInterval(kDeepLTimeoutMs);
	QObject::connect(timer, &QTimer::timeout, reply, [reply] {
		if (reply && reply->isRunning()) {
			reply->abort();
		}
	});
	timer->start();

	QObject::connect(
		reply,
		&QNetworkReply::finished,
		reply,
		[reply, timer, encoded, isDeepLx, onSuccess, onFail] {
			if (!reply) {
				return;
			}
			timer->stop();
			const auto guard = gsl::finally([reply] {
				reply->deleteLater();
			});

			const auto statusAttr = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute);
			const auto statusCode = statusAttr.isValid()
				? statusAttr.toInt()
				: 0;
			const auto httpBad = (statusCode != 0)
				&& ((statusCode < 200) || (statusCode >= 300));
			if ((reply->error() != QNetworkReply::NoError) || httpBad) {
				if (onFail) {
					onFail();
				}
				return;
			}

			const auto rawTranslated = ParseDeepLResponse(
				reply->readAll(),
				isDeepLx);
			if (rawTranslated.trimmed().isEmpty()) {
				if (onFail) {
					onFail();
				}
				return;
			}

			const auto decoded = Html::decodeFromTranslation(
				rawTranslated,
				encoded);
			if (decoded.text.trimmed().isEmpty()) {
				if (onFail) {
					onFail();
				}
				return;
			}

			if (onSuccess) {
				onSuccess(decoded);
			}
		});

	return reply;
}

} // namespace Ayu::Translator

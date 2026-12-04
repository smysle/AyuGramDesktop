// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/translator/implementations/google.h"

#include "ayu/features/translator/html_parser.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Ayu::Translator {
namespace {

constexpr auto kGoogleTranslateUrl
	= "https://translate-pa.googleapis.com/v1/translateHtml";
constexpr auto kGoogleContentType = "application/json+protobuf";
constexpr auto kGoogleDefaultApiKey
	= "AIzaSyATBXajvzQLTDHEQbcpq0Ihe0vWDHmO520";
constexpr auto kGoogleTimeoutMs = 15000;
constexpr auto kMaxGoogleResponseBytes = qint64(4 * 1024 * 1024);

QStringList collectStrings(const QJsonValue &value) {
	QStringList result;
	if (value.isString()) {
		result.push_back(value.toString());
		return result;
	}
	if (value.isArray()) {
		const auto arr = value.toArray();
		for (const auto &item : arr) {
			result.append(collectStrings(item));
		}
		return result;
	}
	if (value.isObject()) {
		const auto obj = value.toObject();
		if (obj.contains(u"text"_q)) {
			result.append(collectStrings(obj.value(u"text"_q)));
		}
		if (obj.contains(u"trans"_q)) {
			result.append(collectStrings(obj.value(u"trans"_q)));
		}
	}
	return result;
}

} // namespace

GoogleTranslator &GoogleTranslator::instance() {
	static GoogleTranslator inst;
	return inst;
}

GoogleTranslator::GoogleTranslator(QObject *parent)
: MultiThreadTranslator(parent) {
}

QPointer<QNetworkReply> GoogleTranslator::startSingleTranslation(
		const MultiThreadArgs &args) {
	const auto &text = args.parsedData.text;
	const auto &fromLang = args.parsedData.fromLang;
	const auto &toLang = args.parsedData.toLang;
	const auto onSuccess = args.onSuccess;
	const auto onFail = args.onFail;

	if (text.empty() || toLang.isEmpty()) {
		if (onFail) {
			onFail();
		}
		return nullptr;
	}

	const auto from = fromLang.trimmed().isEmpty()
		? u"auto"_q
		: fromLang.trimmed();
	const auto to = toLang.trimmed();

	const auto encodeInput = shouldWrapInHtml()
		? text
		: TextWithEntities{ .text = text.text };
	const auto encoded = Html::encodeForTranslation(
		encodeInput,
		Html::MarkupFormat::IdHtml);

	auto preparedText = encoded.encoded;
	preparedText.replace(u"\r\n"_q, u"<br>"_q);
	preparedText.replace(u"\n"_q, u"<br>"_q);

	QJsonArray requestRoot;
	QJsonArray requestPayload;
	QJsonArray requestText;
	requestText.append(preparedText);
	requestPayload.append(requestText);
	requestPayload.append(from);
	requestPayload.append(to);
	requestRoot.append(requestPayload);
	requestRoot.append(u"wt_lib"_q);
	const auto body = QJsonDocument(requestRoot).toJson(
		QJsonDocument::Compact);

	QNetworkRequest req(QUrl(QString::fromLatin1(kGoogleTranslateUrl)));
	req.setHeader(
		QNetworkRequest::UserAgentHeader,
		randomDesktopUserAgent());
	req.setHeader(
		QNetworkRequest::ContentTypeHeader,
		QString::fromLatin1(kGoogleContentType));
	req.setRawHeader(
		QByteArrayLiteral("Accept"),
		QByteArrayLiteral("application/json"));
	req.setRawHeader(
		QByteArrayLiteral("X-Goog-Api-Key"),
		QByteArray(kGoogleDefaultApiKey));

	applyAppProxy(_nam);
	QPointer<QNetworkReply> reply = _nam.post(req, body);

	QObject::connect(
		reply,
		&QNetworkReply::downloadProgress,
		reply,
		[reply](qint64 received, qint64 total) {
			if (reply
				&& ((received > kMaxGoogleResponseBytes)
					|| (total > kMaxGoogleResponseBytes))) {
				reply->abort();
			}
		});

	const auto timer = new QTimer(reply);
	timer->setSingleShot(true);
	timer->setInterval(kGoogleTimeoutMs);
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
		[reply, onSuccess, onFail, timer, encoded] {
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

			const auto responseBody = reply->readAll();
			auto parseError = QJsonParseError();
			const auto doc = QJsonDocument::fromJson(
				responseBody,
				&parseError);
			if ((parseError.error != QJsonParseError::NoError)
				|| !doc.isArray()) {
				if (onFail) {
					onFail();
				}
				return;
			}
			const auto root = doc.array();
			if (root.isEmpty()) {
				if (onFail) {
					onFail();
				}
				return;
			}
			const auto translatedItems = collectStrings(root.at(0));
			const auto combined = translatedItems.join(u" "_q);
			if (combined.trimmed().isEmpty()) {
				if (onFail) {
					onFail();
				}
				return;
			}
			const auto decoded = Html::decodeFromTranslation(
				combined,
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

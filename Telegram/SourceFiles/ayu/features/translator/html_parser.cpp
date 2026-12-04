// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/translator/html_parser.h"

#include <QtCore/QStringView>
#include <algorithm>
#include <array>
#include <optional>
#include <vector>

namespace Ayu::Translator::Html {
namespace {

constexpr auto kMaxEntitySearchLen = qsizetype(32);
constexpr auto kMaxTagLength = qsizetype(8192);
constexpr auto kMaxOpenTagDepth = size_t(64);

struct NamedEntity {
	QLatin1String name;
	char16_t ch = 0;
};

constexpr auto kNamedEntities = std::array<NamedEntity, 28>{ {
	{ QLatin1String("amp", 3), u'&' },
	{ QLatin1String("lt", 2), u'<' },
	{ QLatin1String("gt", 2), u'>' },
	{ QLatin1String("quot", 4), u'"' },
	{ QLatin1String("apos", 4), u'\'' },
	{ QLatin1String("nbsp", 4), u'\u00A0' },
	{ QLatin1String("ndash", 5), u'\u2013' },
	{ QLatin1String("mdash", 5), u'\u2014' },
	{ QLatin1String("hellip", 6), u'\u2026' },
	{ QLatin1String("laquo", 5), u'\u00AB' },
	{ QLatin1String("raquo", 5), u'\u00BB' },
	{ QLatin1String("lsquo", 5), u'\u2018' },
	{ QLatin1String("rsquo", 5), u'\u2019' },
	{ QLatin1String("ldquo", 5), u'\u201C' },
	{ QLatin1String("rdquo", 5), u'\u201D' },
	{ QLatin1String("copy", 4), u'\u00A9' },
	{ QLatin1String("reg", 3), u'\u00AE' },
	{ QLatin1String("trade", 5), u'\u2122' },
	{ QLatin1String("times", 5), u'\u00D7' },
	{ QLatin1String("divide", 6), u'\u00F7' },
	{ QLatin1String("plusmn", 6), u'\u00B1' },
	{ QLatin1String("deg", 3), u'\u00B0' },
	{ QLatin1String("middot", 6), u'\u00B7' },
	{ QLatin1String("bull", 4), u'\u2022' },
	{ QLatin1String("euro", 4), u'\u20AC' },
	{ QLatin1String("pound", 5), u'\u00A3' },
	{ QLatin1String("yen", 3), u'\u00A5' },
	{ QLatin1String("cent", 4), u'\u00A2' },
} };

constexpr auto kKnownHtmlTags = std::array<QLatin1String, 16>{ {
	QLatin1String("b", 1),
	QLatin1String("strong", 6),
	QLatin1String("i", 1),
	QLatin1String("em", 2),
	QLatin1String("u", 1),
	QLatin1String("ins", 3),
	QLatin1String("s", 1),
	QLatin1String("strike", 6),
	QLatin1String("del", 3),
	QLatin1String("tg-spoiler", 10),
	QLatin1String("span", 4),
	QLatin1String("code", 4),
	QLatin1String("pre", 3),
	QLatin1String("blockquote", 10),
	QLatin1String("a", 1),
	QLatin1String("br", 2),
} };

struct IndexedSpan {
	int start = 0;
	int end = 0;
	int originalIndex = 0;
	EntityInText entity = EntityInText(EntityType::Invalid, 0, 0);
};

struct ParsedTag {
	QString name;
	QStringView attrs;
	bool isClosing = false;
	bool isSelfClosing = false;
	bool isComment = false;
};

struct TagAttributes {
	QString id;
	QString dataId;
	QString href;
	QString className;
	bool hasExpandable = false;
};

struct OpenSpan {
	QString tagName;
	EntityType type = EntityType::Invalid;
	QString data;
	int startOffset = 0;
	int sourceId = -1;
	int instanceId = -1;
	bool emitsEntity = false;
};

struct DecodedSpan {
	EntityType type = EntityType::Invalid;
	int offset = 0;
	int length = 0;
	QString data;
	int sourceId = -1;
	int instanceId = -1;
};

[[nodiscard]] bool IsSupportedEntityType(EntityType type) {
	switch (type) {
	case EntityType::Bold:
	case EntityType::Italic:
	case EntityType::Underline:
	case EntityType::StrikeOut:
	case EntityType::Spoiler:
	case EntityType::Code:
	case EntityType::Pre:
	case EntityType::Blockquote:
	case EntityType::CustomUrl:
	case EntityType::MentionName:
	case EntityType::Url:
	case EntityType::Email:
	case EntityType::Mention:
	case EntityType::Hashtag:
	case EntityType::Cashtag:
	case EntityType::BotCommand:
	case EntityType::Phone:
	case EntityType::BankCard:
		return true;
	default:
		return false;
	}
}

[[nodiscard]] bool IsNoTranslateEntity(EntityType type) {
	switch (type) {
	case EntityType::Code:
	case EntityType::Pre:
	case EntityType::MentionName:
	case EntityType::Url:
	case EntityType::Email:
	case EntityType::Mention:
	case EntityType::Hashtag:
	case EntityType::Cashtag:
	case EntityType::BotCommand:
	case EntityType::Phone:
	case EntityType::BankCard:
		return true;
	default:
		return false;
	}
}

[[nodiscard]] QLatin1String TagNameForEntity(EntityType type) {
	switch (type) {
	case EntityType::Bold: return QLatin1String("b");
	case EntityType::Italic: return QLatin1String("i");
	case EntityType::Underline: return QLatin1String("u");
	case EntityType::StrikeOut: return QLatin1String("s");
	case EntityType::Spoiler: return QLatin1String("tg-spoiler");
	case EntityType::Code: return QLatin1String("code");
	case EntityType::Pre: return QLatin1String("pre");
	case EntityType::Blockquote: return QLatin1String("blockquote");
	case EntityType::CustomUrl:
	case EntityType::MentionName:
	case EntityType::Url:
	case EntityType::Email:
	case EntityType::Mention:
	case EntityType::Hashtag:
	case EntityType::Cashtag:
	case EntityType::BotCommand:
	case EntityType::Phone:
	case EntityType::BankCard:
		return QLatin1String("a");
	default:
		return QLatin1String();
	}
}

[[nodiscard]] int NestingPriority(EntityType type) {
	switch (type) {
	case EntityType::Blockquote: return 0;
	case EntityType::Pre: return 1;
	case EntityType::Code: return 2;
	case EntityType::CustomUrl:
	case EntityType::MentionName:
	case EntityType::Url:
	case EntityType::Email:
	case EntityType::Mention:
	case EntityType::Hashtag:
	case EntityType::Cashtag:
	case EntityType::BotCommand:
	case EntityType::Phone:
	case EntityType::BankCard:
		return 3;
	case EntityType::Spoiler: return 4;
	case EntityType::Bold: return 5;
	case EntityType::Italic: return 6;
	case EntityType::Underline: return 7;
	case EntityType::StrikeOut: return 8;
	default: return 9;
	}
}

[[nodiscard]] bool IsAsciiAlpha(QChar ch) {
	const auto uc = ch.unicode();
	return (uc >= 'a' && uc <= 'z') || (uc >= 'A' && uc <= 'Z');
}

[[nodiscard]] bool IsAsciiAlphaNum(QChar ch) {
	const auto uc = ch.unicode();
	return IsAsciiAlpha(ch) || (uc >= '0' && uc <= '9');
}

[[nodiscard]] QString ToAsciiLower(QStringView text) {
	auto result = QString();
	result.reserve(text.size());
	for (const auto ch : text) {
		const auto uc = ch.unicode();
		result.append((uc >= 'A' && uc <= 'Z')
			? QChar(ushort(uc + ('a' - 'A')))
			: ch);
	}
	return result;
}

[[nodiscard]] bool IsKnownHtmlTag(const QString &name) {
	for (const auto &known : kKnownHtmlTags) {
		if (name == known) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] int CanonicalTagGroup(const QString &name) {
	if (name == u"b"_q || name == u"strong"_q) {
		return 1;
	} else if (name == u"i"_q || name == u"em"_q) {
		return 2;
	} else if (name == u"u"_q || name == u"ins"_q) {
		return 3;
	} else if (name == u"s"_q || name == u"strike"_q || name == u"del"_q) {
		return 4;
	}
	return 0;
}

void AppendEscapedHtml(QString &out, QStringView text, bool isAttribute) {
	for (const auto ch : text) {
		switch (ch.unicode()) {
		case '&': out.append(u"&amp;"_q); break;
		case '<': out.append(u"&lt;"_q); break;
		case '>': out.append(u"&gt;"_q); break;
		case '"': out.append(u"&quot;"_q); break;
		case '\n':
			if (isAttribute) {
				out.append(u"&#10;"_q);
			} else {
				out.append(ch);
			}
			break;
		case '\r':
			if (isAttribute) {
				out.append(u"&#13;"_q);
			} else {
				out.append(ch);
			}
			break;
		default:
			out.append(ch);
			break;
		}
	}
}

void AppendOpenTag(
		QString &out,
		int spanId,
		const EntityInText &entity,
		MarkupFormat format) {
	out.append(QChar('<'));
	out.append(TagNameForEntity(entity.type()));
	if (format == MarkupFormat::IdHtml) {
		out.append(u" id=\""_q);
		out.append(QString::number(spanId));
		out.append(QChar('"'));
		if (IsNoTranslateEntity(entity.type())) {
			out.append(u" translate=\"no\""_q);
		}
	} else {
		out.append(u" data-id=\""_q);
		out.append(QString::number(spanId));
		out.append(QChar('"'));
		if (IsNoTranslateEntity(entity.type())) {
			out.append(u" translate=\"no\""_q);
		}
		if (entity.type() == EntityType::CustomUrl
			&& !entity.data().isEmpty()) {
			out.append(u" href=\""_q);
			AppendEscapedHtml(out, entity.data(), true);
			out.append(QChar('"'));
		} else if (entity.type() == EntityType::Pre
			&& !entity.data().isEmpty()) {
			out.append(u" class=\"language-"_q);
			AppendEscapedHtml(out, entity.data(), true);
			out.append(QChar('"'));
		} else if (entity.type() == EntityType::Blockquote
			&& !entity.data().isEmpty()) {
			out.append(u" class=\"expandable\""_q);
		}
	}
	out.append(QChar('>'));
}

void AppendCloseTag(QString &out, EntityType type) {
	out.append(u"</"_q);
	out.append(TagNameForEntity(type));
	out.append(QChar('>'));
}

[[nodiscard]] bool ParseNumericEntityDigits(
		QStringView digits,
		int base,
		uint32 &out) {
	if (digits.isEmpty()) {
		return false;
	}
	auto value = uint32(0);
	for (const auto ch : digits) {
		const auto uc = ch.unicode();
		auto digit = -1;
		if (uc >= '0' && uc <= '9') {
			digit = int(uc - '0');
		} else if (base == 16 && uc >= 'a' && uc <= 'f') {
			digit = 10 + int(uc - 'a');
		} else if (base == 16 && uc >= 'A' && uc <= 'F') {
			digit = 10 + int(uc - 'A');
		} else {
			return false;
		}
		if (value > (0x10FFFFu - uint32(digit)) / uint32(base)) {
			return false;
		}
		value = value * uint32(base) + uint32(digit);
	}
	out = value;
	return value > 0
		&& value <= 0x10FFFFu
		&& (value < 0xD800u || value > 0xDFFFu);
}

[[nodiscard]] bool TryDecodeHtmlEntity(
		QStringView view,
		qsizetype pos,
		QString &out,
		qsizetype &nextPos) {
	const auto len = view.size();
	const auto maxEnd = std::min(len, pos + 1 + kMaxEntitySearchLen);
	auto semiPos = qsizetype(-1);
	for (auto i = pos + 1; i < maxEnd; ++i) {
		const auto ch = view[i];
		if (ch == QChar(';')) {
			semiPos = i;
			break;
		}
		if (ch.isSpace() || ch == QChar('<') || ch == QChar('&')) {
			return false;
		}
	}
	if (semiPos < 0) {
		return false;
	}
	const auto entity = view.mid(pos + 1, semiPos - pos - 1);
	if (entity.isEmpty()) {
		return false;
	}
	if (entity[0] == QChar('#')) {
		auto codePoint = uint32(0);
		const auto parsed = (entity.size() > 2
			&& (entity[1] == QChar('x') || entity[1] == QChar('X')))
			? ParseNumericEntityDigits(entity.mid(2), 16, codePoint)
			: ParseNumericEntityDigits(entity.mid(1), 10, codePoint);
		if (!parsed) {
			return false;
		}
		if (codePoint <= 0xFFFFu) {
			out.append(QChar(ushort(codePoint)));
		} else {
			out.append(QChar(QChar::highSurrogate(codePoint)));
			out.append(QChar(QChar::lowSurrogate(codePoint)));
		}
		nextPos = semiPos + 1;
		return true;
	}
	for (const auto &entry : kNamedEntities) {
		if (entity.compare(entry.name, Qt::CaseInsensitive) == 0) {
			out.append(QChar(entry.ch));
			nextPos = semiPos + 1;
			return true;
		}
	}
	return false;
}

[[nodiscard]] QString DecodeHtmlEntitiesString(QStringView view) {
	if (!view.contains(QChar('&'))) {
		return view.toString();
	}
	auto result = QString();
	result.reserve(view.size());
	const auto len = view.size();
	auto i = qsizetype(0);
	while (i < len) {
		if (view[i] == QChar('&')) {
			auto nextPos = qsizetype(0);
			if (TryDecodeHtmlEntity(view, i, result, nextPos)) {
				i = nextPos;
				continue;
			}
		}
		result.append(view[i]);
		++i;
	}
	return result;
}

[[nodiscard]] bool TryParseTag(
		QStringView view,
		qsizetype pos,
		bool &noMoreComments,
		ParsedTag &tag,
		qsizetype &nextPos) {
	const auto len = view.size();
	if (pos + 1 >= len) {
		return false;
	}
	if (view.mid(pos).startsWith(QLatin1String("<!--", 4))) {
		if (noMoreComments) {
			return false;
		}
		const auto endRel = view.mid(pos + 4).indexOf(
			QLatin1String("-->", 3));
		if (endRel < 0) {
			noMoreComments = true;
			return false;
		}
		tag = ParsedTag{ .isComment = true };
		nextPos = pos + 4 + endRel + 3;
		return true;
	}

	const auto tagLimit = std::min(len, pos + kMaxTagLength);
	auto p = pos + 1;
	auto isClosing = false;
	if (view[p] == QChar('/')) {
		isClosing = true;
		++p;
		if (p >= tagLimit) {
			return false;
		}
	}
	if (!IsAsciiAlpha(view[p])) {
		return false;
	}

	const auto nameStart = p;
	while (p < tagLimit
		&& (IsAsciiAlphaNum(view[p]) || view[p] == QChar('-'))) {
		++p;
	}
	if (p < tagLimit
		&& !view[p].isSpace()
		&& view[p] != QChar('>')
		&& view[p] != QChar('/')) {
		return false;
	}

	const auto tagName = ToAsciiLower(view.mid(nameStart, p - nameStart));
	if (!IsKnownHtmlTag(tagName)) {
		return false;
	}

	const auto attrsStart = p;
	auto quote = QChar(0);
	while (p < tagLimit) {
		const auto c = view[p];
		if (quote != QChar(0)) {
			if (c == quote) {
				quote = QChar(0);
			}
		} else if (c == QChar('"') || c == QChar('\'')) {
			quote = c;
		} else if (c == QChar('<')) {
			return false;
		} else if (c == QChar('>')) {
			break;
		}
		++p;
	}
	if (p >= tagLimit || view[p] != QChar('>')) {
		return false;
	}

	auto attrsEnd = p;
	while (attrsEnd > attrsStart && view[attrsEnd - 1].isSpace()) {
		--attrsEnd;
	}
	if (isClosing && attrsEnd > attrsStart) {
		return false;
	}

	auto isSelfClosing = false;
	if (!isClosing && attrsEnd > attrsStart && view[attrsEnd - 1] == QChar('/')) {
		const auto slashPos = attrsEnd - 1;
		const auto validSlash = (slashPos == attrsStart)
			|| view[slashPos - 1].isSpace()
			|| view[slashPos - 1] == QChar('"')
			|| view[slashPos - 1] == QChar('\'');
		if (validSlash) {
			isSelfClosing = true;
			attrsEnd = slashPos;
		}
	}

	tag = ParsedTag{
		.name = tagName,
		.attrs = view.mid(attrsStart, attrsEnd - attrsStart),
		.isClosing = isClosing,
		.isSelfClosing = isSelfClosing,
		.isComment = false,
	};
	nextPos = p + 1;
	return true;
}

[[nodiscard]] TagAttributes ParseTagAttributes(QStringView attrs) {
	auto result = TagAttributes();
	const auto len = attrs.size();
	auto i = qsizetype(0);
	while (i < len) {
		while (i < len && (attrs[i].isSpace() || attrs[i] == QChar('/'))) {
			++i;
		}
		if (i >= len) {
			break;
		}
		const auto nameStart = i;
		while (i < len
			&& !attrs[i].isSpace()
			&& attrs[i] != QChar('=')
			&& attrs[i] != QChar('/')) {
			++i;
		}
		const auto attrName = ToAsciiLower(attrs.mid(nameStart, i - nameStart));
		while (i < len && attrs[i].isSpace()) {
			++i;
		}
		auto hasValue = false;
		auto rawValue = QStringView();
		if (i < len && attrs[i] == QChar('=')) {
			hasValue = true;
			++i;
			while (i < len && attrs[i].isSpace()) {
				++i;
			}
			if (i < len && (attrs[i] == QChar('"') || attrs[i] == QChar('\''))) {
				const auto quote = attrs[i];
				++i;
				const auto valStart = i;
				while (i < len && attrs[i] != quote) {
					++i;
				}
				rawValue = attrs.mid(valStart, i - valStart);
				if (i < len && attrs[i] == quote) {
					++i;
				}
			} else {
				const auto valStart = i;
				while (i < len && !attrs[i].isSpace()) {
					++i;
				}
				rawValue = attrs.mid(valStart, i - valStart);
			}
		}

		if (attrName == u"id"_q && hasValue) {
			result.id = DecodeHtmlEntitiesString(rawValue);
		} else if (attrName == u"data-id"_q && hasValue) {
			result.dataId = DecodeHtmlEntitiesString(rawValue);
		} else if (attrName == u"href"_q && hasValue) {
			result.href = DecodeHtmlEntitiesString(rawValue);
		} else if (attrName == u"class"_q && hasValue) {
			result.className = DecodeHtmlEntitiesString(rawValue);
		} else if (attrName == u"expandable"_q) {
			result.hasExpandable = true;
		}
	}
	return result;
}

[[nodiscard]] std::optional<int> ParseNonNegativeInt(QStringView text) {
	const auto trimmed = text.trimmed();
	if (trimmed.isEmpty()) {
		return std::nullopt;
	}
	auto ok = false;
	const auto value = trimmed.toInt(&ok);
	if (!ok || value < 0) {
		return std::nullopt;
	}
	return value;
}

[[nodiscard]] bool HasClassToken(QStringView classAttr, QStringView target) {
	const auto len = classAttr.size();
	auto i = qsizetype(0);
	while (i < len) {
		while (i < len && classAttr[i].isSpace()) {
			++i;
		}
		const auto start = i;
		while (i < len && !classAttr[i].isSpace()) {
			++i;
		}
		if (i > start
			&& classAttr.mid(start, i - start).compare(
				target,
				Qt::CaseInsensitive) == 0) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] QString ExtractLanguageClass(QStringView classAttr) {
	constexpr auto kPrefixLen = qsizetype(9);
	const auto len = classAttr.size();
	auto i = qsizetype(0);
	while (i < len) {
		while (i < len && classAttr[i].isSpace()) {
			++i;
		}
		const auto start = i;
		while (i < len && !classAttr[i].isSpace()) {
			++i;
		}
		const auto token = classAttr.mid(start, i - start);
		if (token.size() > kPrefixLen
			&& token.startsWith(u"language-"_q, Qt::CaseInsensitive)) {
			return token.mid(kPrefixLen).toString();
		}
	}
	return {};
}

void AlignSurrogateBounds(const QString &text, int &start, int &end) {
	const auto len = int(text.size());
	if ((start > 0)
		&& (start < len)
		&& text[start].isLowSurrogate()
		&& text[start - 1].isHighSurrogate()) {
		--start;
	}
	if ((end > start)
		&& (end < len)
		&& text[end].isLowSurrogate()
		&& text[end - 1].isHighSurrogate()) {
		++end;
	}
}

[[nodiscard]] bool IsSafeFallbackHref(const QString &href) {
	constexpr auto kSafePrefixes = std::array{
		QLatin1String("http://", 7),
		QLatin1String("https://", 8),
		QLatin1String("tg://", 5),
		QLatin1String("mailto:", 7),
		QLatin1String("ton://", 6),
	};
	for (const auto &prefix : kSafePrefixes) {
		if (href.startsWith(prefix, Qt::CaseInsensitive)) {
			return true;
		}
	}
	return false;
}

void SortEntities(EntitiesInText &entities) {
	std::stable_sort(entities.begin(), entities.end(), [](
			const EntityInText &a,
			const EntityInText &b) {
		if (a.offset() != b.offset()) {
			return a.offset() < b.offset();
		}
		if (a.length() != b.length()) {
			return a.length() > b.length();
		}
		return NestingPriority(a.type()) < NestingPriority(b.type());
	});
}

void NormalizeEntities(TextWithEntities &result) {
	const auto textLen = int64(result.text.size());
	auto cleaned = EntitiesInText();
	cleaned.reserve(result.entities.size());
	for (const auto &entity : result.entities) {
		const auto rawStart = int64(entity.offset());
		const auto rawEnd = rawStart + int64(entity.length());
		auto start = int(std::clamp(rawStart, int64(0), textLen));
		auto end = int(std::clamp(rawEnd, int64(start), textLen));
		if (end > start) {
			AlignSurrogateBounds(result.text, start, end);
			cleaned.push_back(EntityInText(
				entity.type(),
				start,
				end - start,
				entity.data()));
		}
	}
	SortEntities(cleaned);
	cleaned.erase(
		std::unique(cleaned.begin(), cleaned.end(), [](
				const EntityInText &a,
				const EntityInText &b) {
			return a.type() == b.type()
				&& a.offset() == b.offset()
				&& a.length() == b.length()
				&& a.data() == b.data();
		}),
		cleaned.end());
	result.entities = std::move(cleaned);
}

[[nodiscard]] TextWithEntities ParsePlainEntities(const QString &text) {
	auto result = TextWithEntities{ .text = text };
	TextUtilities::ApplyServerCleaning(result);
	TextUtilities::ParseEntities(
		result,
		TextParseLinks
			| TextParseMentions
			| TextParseHashtags
			| TextParseBotCommands);
	TextUtilities::Trim(result);
	NormalizeEntities(result);
	return result;
}

[[nodiscard]] int FindMatchingOpenSpan(
		const std::vector<OpenSpan> &openStack,
		const QString &tagName) {
	for (auto i = int(openStack.size()) - 1; i >= 0; --i) {
		if (openStack[i].tagName == tagName) {
			return i;
		}
	}
	const auto group = CanonicalTagGroup(tagName);
	if (group != 0) {
		for (auto i = int(openStack.size()) - 1; i >= 0; --i) {
			if (CanonicalTagGroup(openStack[i].tagName) == group) {
				return i;
			}
		}
	}
	return -1;
}

} // namespace

QString entitiesToHtml(const TextWithEntities &text) {
	return encodeForTranslation(text, MarkupFormat::Html).encoded;
}

TextWithEntities htmlToEntities(const QString &text) {
	return decodeFromTranslation(
		text,
		EncodedMessage{
			.encoded = QString(),
			.sourceEntities = EntitiesInText(),
			.format = MarkupFormat::Html,
		});
}

EncodedMessage encodeForTranslation(
		const TextWithEntities &text,
		MarkupFormat format) {
	if (format == MarkupFormat::Plain) {
		return EncodedMessage{
			.encoded = text.text,
			.sourceEntities = text.entities,
			.format = MarkupFormat::Plain,
		};
	}

	const auto textLen = int(text.text.size());
	auto spans = std::vector<IndexedSpan>();
	spans.reserve(size_t(text.entities.size()));
	for (auto i = 0; i < int(text.entities.size()); ++i) {
		const auto &entity = text.entities[i];
		if (!IsSupportedEntityType(entity.type())) {
			continue;
		}
		const auto rawStart = int64(entity.offset());
		const auto rawEnd = rawStart + int64(entity.length());
		auto start = int(std::clamp(rawStart, int64(0), int64(textLen)));
		auto end = int(std::clamp(rawEnd, int64(start), int64(textLen)));
		if (end <= start) {
			continue;
		}
		AlignSurrogateBounds(text.text, start, end);
		spans.push_back(IndexedSpan{
			.start = start,
			.end = end,
			.originalIndex = i,
			.entity = EntityInText(
				entity.type(),
				start,
				end - start,
				entity.data()),
		});
	}

	std::sort(spans.begin(), spans.end(), [](
			const IndexedSpan &a,
			const IndexedSpan &b) {
		if (a.start != b.start) {
			return a.start < b.start;
		}
		const auto aLen = a.end - a.start;
		const auto bLen = b.end - b.start;
		if (aLen != bLen) {
			return aLen > bLen;
		}
		const auto aPrio = NestingPriority(a.entity.type());
		const auto bPrio = NestingPriority(b.entity.type());
		if (aPrio != bPrio) {
			return aPrio < bPrio;
		}
		return a.originalIndex < b.originalIndex;
	});

	auto result = EncodedMessage{
		.format = format,
	};
	result.sourceEntities.reserve(qsizetype(spans.size()));
	auto boundaries = std::vector<int>();
	boundaries.reserve(spans.size() * 2 + 2);
	boundaries.push_back(0);
	boundaries.push_back(textLen);
	for (const auto &span : spans) {
		result.sourceEntities.push_back(span.entity);
		boundaries.push_back(span.start);
		boundaries.push_back(span.end);
	}
	std::sort(boundaries.begin(), boundaries.end());
	boundaries.erase(
		std::unique(boundaries.begin(), boundaries.end()),
		boundaries.end());

	result.encoded.reserve(textLen + int(spans.size()) * 24);
	const auto view = QStringView(text.text);
	auto openStack = std::vector<int>();
	auto toOpen = std::vector<int>();
	auto nextSpan = size_t(0);

	for (auto k = size_t(0); k < boundaries.size(); ++k) {
		const auto pos = boundaries[k];
		toOpen.clear();

		auto lowestClosing = -1;
		for (auto j = 0; j < int(openStack.size()); ++j) {
			if (spans[openStack[j]].end <= pos) {
				lowestClosing = j;
				break;
			}
		}
		if (lowestClosing >= 0) {
			while (int(openStack.size()) > lowestClosing) {
				const auto id = openStack.back();
				openStack.pop_back();
				AppendCloseTag(result.encoded, spans[id].entity.type());
				if (spans[id].end > pos) {
					toOpen.push_back(id);
				}
			}
		}

		while (nextSpan < spans.size() && spans[nextSpan].start == pos) {
			toOpen.push_back(int(nextSpan));
			++nextSpan;
		}

		if (!toOpen.empty()) {
			std::sort(toOpen.begin(), toOpen.end(), [&](int a, int b) {
				if (spans[a].end != spans[b].end) {
					return spans[a].end > spans[b].end;
				}
				const auto aPrio = NestingPriority(spans[a].entity.type());
				const auto bPrio = NestingPriority(spans[b].entity.type());
				if (aPrio != bPrio) {
					return aPrio < bPrio;
				}
				return a < b;
			});
			for (const auto id : toOpen) {
				AppendOpenTag(
					result.encoded,
					id,
					result.sourceEntities[id],
					format);
				openStack.push_back(id);
			}
		}

		if (k + 1 < boundaries.size()) {
			const auto nextPos = boundaries[k + 1];
			AppendEscapedHtml(
				result.encoded,
				view.mid(pos, nextPos - pos),
				false);
		}
	}

	return result;
}

TextWithEntities decodeFromTranslation(
		const QString &translated,
		const EncodedMessage &encoded) {
	if (encoded.format == MarkupFormat::Plain) {
		return ParsePlainEntities(translated);
	}

	const auto view = QStringView(translated);
	const auto len = view.size();
	auto outText = QString();
	outText.reserve(len);

	auto openStack = std::vector<OpenSpan>();
	auto decodedSpans = std::vector<DecodedSpan>();
	auto nextInstanceId = 0;

	const auto finalizeSpan = [&](const OpenSpan &span, int endOffset) {
		const auto length = endOffset - span.startOffset;
		if (span.emitsEntity && length > 0 && span.type != EntityType::Invalid) {
			decodedSpans.push_back(DecodedSpan{
				.type = span.type,
				.offset = span.startOffset,
				.length = length,
				.data = span.data,
				.sourceId = span.sourceId,
				.instanceId = span.instanceId,
			});
		}
	};

	auto noMoreComments = false;
	auto i = qsizetype(0);
	while (i < len) {
		const auto ch = view[i];
		if (ch == QChar('<')) {
			auto tag = ParsedTag();
			auto nextPos = qsizetype(0);
			if (TryParseTag(view, i, noMoreComments, tag, nextPos)) {
				i = nextPos;
				if (tag.isComment) {
					continue;
				}
				if (tag.name == u"br"_q) {
					if (!tag.isClosing) {
						outText.append(QChar('\n'));
					}
					continue;
				}
				if (tag.isClosing) {
					const auto matchIdx = FindMatchingOpenSpan(
						openStack,
						tag.name);
					if (matchIdx < 0) {
						continue;
					}
					const auto currentOffset = int(outText.size());
					auto reopen = std::vector<OpenSpan>();
					while (int(openStack.size()) > matchIdx + 1) {
						auto top = std::move(openStack.back());
						openStack.pop_back();
						finalizeSpan(top, currentOffset);
						top.startOffset = currentOffset;
						reopen.push_back(std::move(top));
					}
					const auto matched = std::move(openStack.back());
					openStack.pop_back();
					finalizeSpan(matched, currentOffset);
					for (auto it = reopen.rbegin()
						; it != reopen.rend()
						; ++it) {
						openStack.push_back(std::move(*it));
					}
					continue;
				}
				if (tag.isSelfClosing
					|| (openStack.size() >= kMaxOpenTagDepth)) {
					continue;
				}

				const auto attrs = ParseTagAttributes(tag.attrs);
				auto span = OpenSpan{
					.tagName = tag.name,
					.startOffset = int(outText.size()),
					.instanceId = nextInstanceId++,
				};

				auto matchedSourceId = std::optional<int>();
				if (!attrs.id.isEmpty()) {
					const auto parsed = ParseNonNegativeInt(attrs.id);
					if (parsed
						&& *parsed < int(encoded.sourceEntities.size())) {
						matchedSourceId = parsed;
					}
				}
				if (!matchedSourceId && !attrs.dataId.isEmpty()) {
					const auto parsed = ParseNonNegativeInt(attrs.dataId);
					if (parsed
						&& *parsed < int(encoded.sourceEntities.size())) {
						matchedSourceId = parsed;
					}
				}
				if (matchedSourceId) {
					const auto &src = encoded.sourceEntities[*matchedSourceId];
					if (IsSupportedEntityType(src.type())) {
						span.sourceId = *matchedSourceId;
						span.type = src.type();
						span.data = src.data();
						span.emitsEntity = true;
					}
				}

				if (!span.emitsEntity) {
					if (tag.name == u"b"_q || tag.name == u"strong"_q) {
						span.type = EntityType::Bold;
						span.emitsEntity = true;
					} else if (tag.name == u"i"_q || tag.name == u"em"_q) {
						span.type = EntityType::Italic;
						span.emitsEntity = true;
					} else if (tag.name == u"u"_q || tag.name == u"ins"_q) {
						span.type = EntityType::Underline;
						span.emitsEntity = true;
					} else if (tag.name == u"s"_q
						|| tag.name == u"strike"_q
						|| tag.name == u"del"_q) {
						span.type = EntityType::StrikeOut;
						span.emitsEntity = true;
					} else if (tag.name == u"tg-spoiler"_q) {
						span.type = EntityType::Spoiler;
						span.emitsEntity = true;
					} else if (tag.name == u"span"_q) {
						if (HasClassToken(attrs.className, u"tg-spoiler"_q)) {
							span.type = EntityType::Spoiler;
							span.emitsEntity = true;
						}
					} else if (tag.name == u"code"_q) {
						if (!openStack.empty()
							&& openStack.back().type == EntityType::Pre) {
							if (openStack.back().data.isEmpty()) {
								openStack.back().data = ExtractLanguageClass(
									attrs.className);
							}
						} else {
							span.type = EntityType::Code;
							span.emitsEntity = true;
						}
					} else if (tag.name == u"pre"_q) {
						span.type = EntityType::Pre;
						span.data = ExtractLanguageClass(attrs.className);
						span.emitsEntity = true;
					} else if (tag.name == u"blockquote"_q) {
						span.type = EntityType::Blockquote;
						if (attrs.hasExpandable
							|| HasClassToken(
								attrs.className,
								u"expandable"_q)) {
							span.data = u"1"_q;
						}
						span.emitsEntity = true;
					} else if (tag.name == u"a"_q) {
						const auto trimmedHref = attrs.href.trimmed();
						if (!trimmedHref.isEmpty()
							&& IsSafeFallbackHref(trimmedHref)) {
							span.type = EntityType::CustomUrl;
							span.data = trimmedHref;
							span.emitsEntity = true;
						}
					}
				}

				openStack.push_back(std::move(span));
				continue;
			}
		} else if (ch == QChar('&')) {
			auto nextPos = qsizetype(0);
			if (TryDecodeHtmlEntity(view, i, outText, nextPos)) {
				i = nextPos;
				continue;
			}
		}
		outText.append(ch);
		++i;
	}

	const auto finalOffset = int(outText.size());
	while (!openStack.empty()) {
		const auto top = std::move(openStack.back());
		openStack.pop_back();
		finalizeSpan(top, finalOffset);
	}

	std::stable_sort(decodedSpans.begin(), decodedSpans.end(), [](
			const DecodedSpan &a,
			const DecodedSpan &b) {
		if (a.offset != b.offset) {
			return a.offset < b.offset;
		}
		if (a.length != b.length) {
			return a.length > b.length;
		}
		return NestingPriority(a.type) < NestingPriority(b.type);
	});

	auto merged = std::vector<DecodedSpan>();
	merged.reserve(decodedSpans.size());
	auto lastBySource = std::vector<int>(
		size_t(encoded.sourceEntities.size()),
		-1);
	auto lastByInstance = std::vector<int>(size_t(nextInstanceId), -1);
	for (const auto &span : decodedSpans) {
		const auto prevIdx = ((span.sourceId >= 0)
				&& (span.sourceId < int(lastBySource.size())))
			? lastBySource[span.sourceId]
			: ((span.instanceId >= 0)
					&& (span.instanceId < int(lastByInstance.size())))
			? lastByInstance[span.instanceId]
			: -1;
		auto didMerge = false;
		if (prevIdx >= 0) {
			auto &prev = merged[prevIdx];
			const auto prevEnd = prev.offset + prev.length;
			if ((prev.type == span.type)
				&& (prev.data == span.data)
				&& (prevEnd >= span.offset)) {
				const auto newEnd = std::max(
					prevEnd,
					span.offset + span.length);
				prev.length = newEnd - prev.offset;
				didMerge = true;
			}
		}
		if (!didMerge) {
			const auto idx = int(merged.size());
			merged.push_back(span);
			if ((span.sourceId >= 0)
				&& (span.sourceId < int(lastBySource.size()))) {
				lastBySource[span.sourceId] = idx;
			}
			if ((span.instanceId >= 0)
				&& (span.instanceId < int(lastByInstance.size()))) {
				lastByInstance[span.instanceId] = idx;
			}
		}
	}

	auto result = TextWithEntities{ .text = std::move(outText) };
	result.entities.reserve(qsizetype(merged.size()));
	for (const auto &span : merged) {
		result.entities.push_back(EntityInText(
			span.type,
			span.offset,
			span.length,
			span.data));
	}
	NormalizeEntities(result);

	TextUtilities::ApplyServerCleaning(result);
	if (result.entities.empty()) {
		TextUtilities::ParseEntities(
			result,
			TextParseLinks
				| TextParseMentions
				| TextParseHashtags
				| TextParseBotCommands);
	}
	TextUtilities::Trim(result);
	NormalizeEntities(result);
	return result;
}

} // namespace Ayu::Translator::Html

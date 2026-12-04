// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/url_hygiene/url_hygiene.h"

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "unicode/regex.h"

#include <QtCore/QStringList>
#include <QtCore/QUrl>
#include <array>
#include <memory>
#include <mutex>
#include <optional>

namespace Ayu::UrlHygiene {
namespace {

constexpr auto kMaxHostLength = 253;
constexpr auto kMaxDnsLabelLength = 63;
constexpr auto kMaxRegexCacheEntries = size_t(64);
constexpr auto kMaxRewrittenUrlLength = 8192;
constexpr auto kRegexTimeLimitSteps = int32_t(2000);
constexpr auto kRegexStackLimitBytes = int32_t(256 * 1024);

[[nodiscard]] bool IsHttpUrl(const QUrl &url) {
	if (!url.isValid() || url.host().isEmpty()) {
		return false;
	}
	const auto scheme = url.scheme().toLower();
	return (scheme == u"http"_q) || (scheme == u"https"_q);
}

[[nodiscard]] QString NormalizeHost(QString host) {
	host = host.trimmed().toLower();
	while (host.endsWith(u'.')) {
		host.chop(1);
	}
	return host;
}

[[nodiscard]] bool IsValidHostName(const QString &rawHost) {
	const auto host = NormalizeHost(rawHost);
	if (host.isEmpty()
		|| host.size() > kMaxHostLength
		|| !host.contains(u'.')
		|| host.startsWith(u'.')
		|| host.endsWith(u'.')
		|| host.startsWith(u'-')
		|| host.endsWith(u'-')
		|| host.contains(u".."_q)) {
		return false;
	}
	static const auto kForbiddenHostChars = u"/?#@:\\=*"_q;
	for (const auto ch : host) {
		if (ch.isSpace()
			|| ch <= QChar(0x1F)
			|| kForbiddenHostChars.contains(ch)) {
			return false;
		}
	}
	const auto ace = QUrl::toAce(host);
	if (ace.isEmpty() || ace.size() > kMaxHostLength) {
		return false;
	}
	const auto labels = QString::fromLatin1(ace).split(u'.');
	for (const auto &label : labels) {
		if (label.isEmpty()
			|| label.size() > kMaxDnsLabelLength
			|| label.startsWith(u'-')
			|| label.endsWith(u'-')) {
			return false;
		}
		for (const auto ch : label) {
			const auto isAsciiAlnum = (ch >= u'a' && ch <= u'z')
				|| (ch >= u'A' && ch <= u'Z')
				|| (ch >= u'0' && ch <= u'9');
			if (!isAsciiAlnum && ch != u'-') {
				return false;
			}
		}
	}
	return true;
}

[[nodiscard]] bool IsSafeRegexReplacement(const QString &replacement) {
	const auto trimmed = replacement.trimmed();
	if (trimmed.isEmpty()) {
		return false;
	}
	static const auto kUnsafePrefixes = std::array{
		u"javascript:"_q,
		u"vbscript:"_q,
		u"data:"_q,
		u"file:"_q,
	};
	for (const auto &prefix : kUnsafePrefixes) {
		if (trimmed.startsWith(prefix, Qt::CaseInsensitive)) {
			return false;
		}
	}
	const auto schemeSep = trimmed.indexOf(u"://"_q);
	if (schemeSep >= 0) {
		const auto scheme = trimmed.left(schemeSep).toLower();
		const auto isAllowedScheme = (scheme == u"http"_q)
			|| (scheme == u"https"_q)
			|| scheme.startsWith(u'$');
		if (!isAllowedScheme) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] std::shared_ptr<const icu::RegexPattern> CompileRegexPattern(
		const QString &pattern) {
	if (pattern.isEmpty()) {
		return nullptr;
	}
	auto status = U_ZERO_ERROR;
	const auto icuPattern = icu::UnicodeString(
		false,
		reinterpret_cast<const UChar*>(pattern.constData()),
		static_cast<int32_t>(pattern.size()));
	auto compiled = std::shared_ptr<const icu::RegexPattern>(
		icu::RegexPattern::compile(
			icuPattern,
			UREGEX_CASE_INSENSITIVE,
			status));
	if (U_FAILURE(status) || !compiled) {
		return nullptr;
	}
	return compiled;
}

[[nodiscard]] std::shared_ptr<const icu::RegexPattern> GetCompiledRegexPattern(
		const QString &pattern) {
	if (pattern.isEmpty()) {
		return nullptr;
	}
	static auto mutex = std::mutex();
	static auto cache = base::flat_map<
		QString,
		std::shared_ptr<const icu::RegexPattern>>();
	{
		const auto lock = std::lock_guard(mutex);
		const auto it = cache.find(pattern);
		if (it != cache.end()) {
			return it->second;
		}
	}
	auto compiled = CompileRegexPattern(pattern);
	if (!compiled) {
		return nullptr;
	}
	const auto lock = std::lock_guard(mutex);
	if (cache.size() >= kMaxRegexCacheEntries) {
		cache.clear();
	}
	cache.emplace(pattern, compiled);
	return compiled;
}

[[nodiscard]] bool IsValidRegexPattern(const QString &pattern) {
	return CompileRegexPattern(pattern) != nullptr;
}

[[nodiscard]] std::optional<QString> ReplaceFirstBounded(
		const icu::RegexPattern &pattern,
		const QString &input,
		const QString &replacement) {
	const auto icuInput = icu::UnicodeString(
		false,
		reinterpret_cast<const UChar*>(input.constData()),
		static_cast<int32_t>(input.size()));
	auto status = U_ZERO_ERROR;
	const auto matcher = std::unique_ptr<icu::RegexMatcher>(
		pattern.matcher(icuInput, status));
	if (U_FAILURE(status) || !matcher) {
		return std::nullopt;
	}
	matcher->setTimeLimit(kRegexTimeLimitSteps, status);
	matcher->setStackLimit(kRegexStackLimitBytes, status);
	if (U_FAILURE(status)) {
		return std::nullopt;
	}
	const auto matched = matcher->find(status);
	if (U_FAILURE(status) || !matched) {
		return std::nullopt;
	}
	const auto icuReplacement = icu::UnicodeString(
		false,
		reinterpret_cast<const UChar*>(replacement.constData()),
		static_cast<int32_t>(replacement.size()));
	auto output = icu::UnicodeString();
	matcher->appendReplacement(output, icuReplacement, status);
	if (U_FAILURE(status)) {
		return std::nullopt;
	}
	matcher->appendTail(output);
	if (output.isBogus() || output.length() > kMaxRewrittenUrlLength) {
		return std::nullopt;
	}
	if (output.isEmpty()) {
		return QString();
	}
	return QString(
		reinterpret_cast<const QChar*>(output.getBuffer()),
		static_cast<qsizetype>(output.length()));
}

[[nodiscard]] std::optional<QString> MatchHostReplacement(
		const QString &urlHost,
		const QString &rawRuleHost,
		const QString &rawReplacementHost) {
	const auto ruleHost = NormalizeHost(rawRuleHost);
	const auto replacementHost = NormalizeHost(rawReplacementHost);
	if (!IsValidHostName(ruleHost) || !IsValidHostName(replacementHost)) {
		return std::nullopt;
	}
	if (urlHost == ruleHost) {
		return replacementHost;
	}
	static const auto kCommonSubdomains = std::array{
		u"www."_q,
		u"mobile."_q,
		u"m."_q,
	};
	for (const auto &prefix : kCommonSubdomains) {
		if (ruleHost.startsWith(prefix)) {
			return std::nullopt;
		}
	}
	for (const auto &prefix : kCommonSubdomains) {
		if (urlHost == (prefix + ruleHost)) {
			return replacementHost;
		}
	}
	if (ruleHost == u"tiktok.com"_q
		&& urlHost.endsWith(u".tiktok.com"_q)) {
		const auto sub = urlHost.left(urlHost.size() - ruleHost.size());
		const auto candidate = sub + replacementHost;
		if (IsValidHostName(candidate)) {
			return candidate;
		}
	}
	return std::nullopt;
}

[[nodiscard]] bool IsHostOnlyRegexRule(
		const QString &pattern,
		const QString &replacement) {
	static const auto kUrlDelimiters = std::array{
		u"://"_q,
		u"/"_q,
		u"?"_q,
		u"#"_q,
	};
	for (const auto &delimiter : kUrlDelimiters) {
		if (pattern.contains(delimiter) || replacement.contains(delimiter)) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] std::optional<QString> ApplyRegexRule(
		const QString &url,
		const QUrl &parsed,
		const QString &urlHost,
		const LinkPreviewRule &rule) {
	const auto pattern = rule.match.trimmed();
	const auto replacement = rule.replacement.trimmed();
	if (pattern.isEmpty()
		|| replacement.isEmpty()
		|| !IsSafeRegexReplacement(replacement)) {
		return std::nullopt;
	}
	const auto compiled = GetCompiledRegexPattern(pattern);
	if (!compiled) {
		return std::nullopt;
	}
	if (IsHostOnlyRegexRule(pattern, replacement)) {
		const auto replacedHost = ReplaceFirstBounded(
			*compiled,
			urlHost,
			replacement);
		if (!replacedHost) {
			return std::nullopt;
		}
		const auto normalizedHost = NormalizeHost(*replacedHost);
		if (!IsValidHostName(normalizedHost)) {
			return std::nullopt;
		}
		auto rewritten = parsed;
		rewritten.setHost(normalizedHost);
		if (!IsHttpUrl(rewritten)) {
			return std::nullopt;
		}
		return QString::fromUtf8(rewritten.toEncoded());
	}
	const auto replacedUrl = ReplaceFirstBounded(*compiled, url, replacement);
	if (!replacedUrl) {
		return std::nullopt;
	}
	const auto candidateUrl = QUrl(*replacedUrl);
	if (!IsHttpUrl(candidateUrl)) {
		return std::nullopt;
	}
	return QString::fromUtf8(candidateUrl.toEncoded());
}

[[nodiscard]] bool ShouldSkipAuthUrl(
		const QString &url,
		const QUrl &parsed,
		const QString &host) {
	static const auto kAuthMarkers = std::array{
		u"autologin_token"_q,
		u"oauth"_q,
		u"redirect_uri"_q,
		u"code_challenge"_q,
		u"samlrequest"_q,
		u"samlresponse"_q,
	};
	for (const auto &marker : kAuthMarkers) {
		if (url.contains(marker, Qt::CaseInsensitive)) {
			return true;
		}
	}
	static const auto kAuthTokens = base::flat_set<QString>{
		u"auth"_q,
		u"authorize"_q,
		u"callback"_q,
		u"login"_q,
		u"oauth"_q,
		u"oauth2"_q,
		u"oidc"_q,
		u"openid"_q,
		u"saml"_q,
		u"saml2"_q,
		u"sign-in"_q,
		u"sign_in"_q,
		u"signin"_q,
		u"sso"_q,
	};
	const auto path = parsed.path().toLower();
	for (const auto &segment : path.split(u'/', Qt::SkipEmptyParts)) {
		const auto dot = segment.indexOf(u'.');
		const auto stem = (dot > 0) ? segment.left(dot) : segment;
		if (kAuthTokens.contains(stem)) {
			return true;
		}
		for (const auto &part : stem.split(u'-', Qt::SkipEmptyParts)) {
			for (const auto &sub : part.split(u'_', Qt::SkipEmptyParts)) {
				if (kAuthTokens.contains(sub)) {
					return true;
				}
			}
		}
	}
	const auto firstDot = host.indexOf(u'.');
	if (firstDot > 0 && kAuthTokens.contains(host.left(firstDot))) {
		return true;
	}
	return false;
}

[[nodiscard]] bool IsBilibiliHost(const QString &host) {
	return (host == u"bilibili.com"_q)
		|| host.endsWith(u".bilibili.com"_q)
		|| (host == u"b23.tv"_q)
		|| host.endsWith(u".b23.tv"_q);
}

[[nodiscard]] bool IsSignedQueryParam(const QString &key) {
	static const auto kSignedKeys = base::flat_set<QString>{
		u"hmac"_q,
		u"sig"_q,
		u"signature"_q,
		u"x-amz-signature"_q,
		u"x-cos-signature"_q,
		u"x-goog-signature"_q,
		u"x-oss-signature"_q,
	};
	return kSignedKeys.contains(key);
}

[[nodiscard]] bool IsTwitterHost(const QString &host) {
	return (host == u"x.com"_q)
		|| host.endsWith(u".x.com"_q)
		|| (host == u"twitter.com"_q)
		|| host.endsWith(u".twitter.com"_q);
}

[[nodiscard]] bool IsShareTokenValue(const QString &value) {
	if (value.isEmpty()) {
		return false;
	}
	for (const auto ch : value) {
		if (!ch.isLetterOrNumber() && ch != u'_' && ch != u'-') {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool IsTrackingQueryParam(
		const QString &key,
		const QString &value,
		const QString &host) {
	static const auto kTrackingPrefixes = std::array{
		u"utm_"_q,
		u"mc_"_q,
		u"_hs"_q,
		u"hsa_"_q,
		u"mtm_"_q,
		u"pk_"_q,
		u"oly_"_q,
		u"vero_"_q,
		u"icid_"_q,
	};
	for (const auto &prefix : kTrackingPrefixes) {
		if (key.startsWith(prefix)) {
			return true;
		}
	}
	static const auto kTrackingExact = base::flat_set<QString>{
		u"dclid"_q,
		u"fbclid"_q,
		u"from_spmid"_q,
		u"gbraid"_q,
		u"gclid"_q,
		u"icid"_q,
		u"igsh"_q,
		u"igshid"_q,
		u"li_fat_id"_q,
		u"msclkid"_q,
		u"ref_src"_q,
		u"ref_url"_q,
		u"share_medium"_q,
		u"share_plat"_q,
		u"share_session_id"_q,
		u"share_source"_q,
		u"share_tag"_q,
		u"share_times"_q,
		u"si"_q,
		u"spm_id_from"_q,
		u"ttclid"_q,
		u"twclid"_q,
		u"vd_source"_q,
		u"wbraid"_q,
		u"yclid"_q,
	};
	if (kTrackingExact.contains(key)) {
		return true;
	}
	if (IsBilibiliHost(host)) {
		if (key == u"ts"_q || key == u"bbid"_q) {
			return true;
		}
	}
	if (IsTwitterHost(host)) {
		if (key == u"s"_q) {
			return true;
		}
		if (key == u"t"_q && IsShareTokenValue(value)) {
			return true;
		}
	}
	return false;
}

} // namespace

QString rewriteLinkPreviewUrl(
		const QString &url,
		const std::vector<LinkPreviewRule> &rules) {
	if (url.isEmpty() || rules.empty()) {
		return url;
	}
	const auto parsed = QUrl(url);
	if (!IsHttpUrl(parsed)) {
		return url;
	}
	const auto urlHost = NormalizeHost(parsed.host());
	if (urlHost.isEmpty()) {
		return url;
	}
	for (const auto &rule : rules) {
		if (!rule.enabled) {
			continue;
		}
		if (rule.isRegex) {
			const auto rewritten = ApplyRegexRule(url, parsed, urlHost, rule);
			if (rewritten) {
				return *rewritten;
			}
			continue;
		}
		const auto newHost = MatchHostReplacement(
			urlHost,
			rule.match,
			rule.replacement);
		if (!newHost) {
			continue;
		}
		auto rewritten = parsed;
		rewritten.setHost(*newHost);
		if (IsHttpUrl(rewritten)) {
			return QString::fromUtf8(rewritten.toEncoded());
		}
	}
	return url;
}

QString rewriteLinkPreviewUrl(const QString &url) {
	return rewriteLinkPreviewUrl(
		url,
		AyuSettings::getInstance().linkPreviewRules());
}

QString formatRulesForEditor(const std::vector<LinkPreviewRule> &rules) {
	auto lines = QStringList();
	lines.reserve(static_cast<qsizetype>(rules.size()));
	for (const auto &rule : rules) {
		const auto match = rule.match.trimmed();
		const auto replacement = rule.replacement.trimmed();
		if (match.isEmpty() || replacement.isEmpty()) {
			continue;
		}
		auto line = QString();
		if (!rule.enabled) {
			line.append(u'#');
		}
		if (rule.isRegex) {
			line.append(u"regex:"_q);
		}
		line.append(match);
		line.append(u'=');
		line.append(replacement);
		lines.append(std::move(line));
	}
	return lines.join(u'\n');
}

ParseRulesResult parseRulesFromEditor(const QString &text) {
	auto result = ParseRulesResult();
	auto normalized = text;
	normalized.replace(u"\r\n"_q, u"\n"_q);
	normalized.replace(u'\r', u'\n');

	const auto lines = normalized.split(u'\n');
	auto lineNumber = 0;
	for (const auto &rawLine : lines) {
		++lineNumber;
		const auto trimmed = rawLine.trimmed();
		if (trimmed.isEmpty()) {
			continue;
		}
		auto enabled = true;
		auto content = trimmed;
		if (content.startsWith(u'#')) {
			enabled = false;
			content = content.mid(1).trimmed();
			if (content.isEmpty() || !content.contains(u'=')) {
				continue;
			}
		}
		const auto regexPrefix = u"regex:"_q;
		if (content.startsWith(regexPrefix, Qt::CaseInsensitive)) {
			const auto body = content.mid(regexPrefix.size());
			const auto eq = body.indexOf(u'=');
			if (eq <= 0) {
				if (!enabled) {
					continue;
				}
				result.errorLine = lineNumber;
				return result;
			}
			const auto pattern = body.left(eq).trimmed();
			const auto replacement = body.mid(eq + 1).trimmed();
			if (pattern.isEmpty()
				|| replacement.isEmpty()
				|| !IsSafeRegexReplacement(replacement)
				|| !IsValidRegexPattern(pattern)) {
				if (!enabled) {
					continue;
				}
				result.errorLine = lineNumber;
				return result;
			}
			result.rules.push_back(LinkPreviewRule{
				.match = pattern,
				.replacement = replacement,
				.isRegex = true,
				.enabled = enabled,
			});
			continue;
		}
		const auto eq = content.indexOf(u'=');
		if (eq <= 0) {
			if (!enabled) {
				continue;
			}
			result.errorLine = lineNumber;
			return result;
		}
		const auto match = NormalizeHost(content.left(eq));
		const auto replacement = NormalizeHost(content.mid(eq + 1));
		if (!IsValidHostName(match) || !IsValidHostName(replacement)) {
			if (!enabled) {
				continue;
			}
			result.errorLine = lineNumber;
			return result;
		}
		result.rules.push_back(LinkPreviewRule{
			.match = match,
			.replacement = replacement,
			.isRegex = false,
			.enabled = enabled,
		});
	}
	result.ok = true;
	return result;
}

QString stripTrackingParams(const QString &url) {
	if (url.isEmpty() || !url.contains(u'?')) {
		return url;
	}
	auto parsed = QUrl(url);
	if (!IsHttpUrl(parsed) || !parsed.hasQuery()) {
		return url;
	}
	const auto host = NormalizeHost(parsed.host());
	if (host.isEmpty() || ShouldSkipAuthUrl(url, parsed, host)) {
		return url;
	}
	const auto rawQuery = parsed.query(QUrl::FullyEncoded);
	if (rawQuery.isEmpty()) {
		return url;
	}
	auto kept = QStringList();
	auto removed = false;
	for (const auto &part : rawQuery.split(u'&')) {
		if (part.isEmpty()) {
			kept.append(part);
			continue;
		}
		const auto eq = part.indexOf(u'=');
		const auto rawKey = (eq >= 0) ? part.left(eq) : part;
		const auto rawValue = (eq >= 0) ? part.mid(eq + 1) : QString();
		const auto key = QUrl::fromPercentEncoding(rawKey.toUtf8()).toLower();
		if (IsSignedQueryParam(key)) {
			return url;
		}
		const auto value = (eq >= 0)
			? QUrl::fromPercentEncoding(rawValue.toUtf8())
			: QString();
		if (IsTrackingQueryParam(key, value, host)) {
			removed = true;
			continue;
		}
		kept.append(part);
	}
	if (!removed) {
		return url;
	}
	while (!kept.isEmpty() && kept.first().isEmpty()) {
		kept.removeFirst();
	}
	while (!kept.isEmpty() && kept.last().isEmpty()) {
		kept.removeLast();
	}
	if (kept.isEmpty()) {
		parsed.setQuery(QString());
	} else {
		parsed.setQuery(kept.join(u'&'), QUrl::StrictMode);
	}
	if (!parsed.isValid()) {
		return url;
	}
	return QString::fromUtf8(parsed.toEncoded());
}

} // namespace Ayu::UrlHygiene

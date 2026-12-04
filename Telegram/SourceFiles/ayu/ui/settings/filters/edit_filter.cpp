// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/settings/filters/edit_filter.h"

#include "lang_auto.h"
#include "ayu/ayu_settings.h"
#include "ayu/data/ayu_database.h"
#include "ayu/features/filters/filters_cache_controller.h"
#include "ayu/ui/toasts.h"
#include "base/event_filter.h"
#include "base/platform/base_platform_info.h"
#include "boxes/delete_messages_box.h"
#include "core/mime_type.h"
#include "lang/lang_text_entity.h"
#include "media/audio/media_audio.h"
#include "media/view/media_view_pip.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_window.h"
#include "ui/ui_utility.h"
#include "ui/boxes/confirm_box.h"
#include "ui/text/text.h"
#include "ui/toast/toast.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>

namespace Settings {

namespace {

constexpr auto kReDoSTimeLimitSteps = int32_t(200);
constexpr auto kReDoSStackLimitBytes = int32_t(256 * 1024);
constexpr auto kReDoSProbeSmallLen = int32_t(2048);
constexpr auto kReDoSProbeLargeLen = int32_t(4096);
constexpr auto kReDoSMinBlowupUs = int64_t(5000);

[[nodiscard]] bool IsRegexMetaChar(char16_t ch) {
	static constexpr auto kMeta = std::array<char16_t, 14>{
		u'^', u'$', u'.', u'*', u'+', u'?', u'(',
		u')', u'[', u']', u'{', u'}', u'|', u'\\',
	};
	for (const auto entry : kMeta) {
		if (ch == entry) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool IsDefaultProbeChar(char16_t ch) {
	return (ch == u'a') || (ch == u'A') || (ch == u'x') || (ch == u'X');
}

[[nodiscard]] char16_t ExtractProbeLiteralChar(const QString &pattern) {
	const auto len = pattern.size();
	for (auto i = 0; i < len; ++i) {
		const auto ch = pattern[i].unicode();
		if (ch == u'\\') {
			if (i + 1 >= len) {
				break;
			}
			const auto next = pattern[++i].unicode();
			if (next == u'd' || next == u'w') {
				return u'0';
			} else if (next == u's') {
				return u' ';
			} else if (next == u't') {
				return u'\t';
			} else if (next == u'n') {
				return u'\n';
			} else if (next >= 0x20
				&& !QChar(next).isLetterOrNumber()
				&& !IsDefaultProbeChar(next)) {
				return next;
			}
			continue;
		}
		if (ch == u'('
			&& (i + 1 < len)
			&& (pattern[i + 1].unicode() == u'?')) {
			i += 2;
			if (i < len && pattern[i].unicode() == u'<') {
				++i;
				if (i < len
					&& (pattern[i].unicode() == u'='
						|| pattern[i].unicode() == u'!')) {
					continue;
				}
				while (i < len && pattern[i].unicode() != u'>') {
					++i;
				}
				continue;
			}
			while (i < len) {
				const auto g = pattern[i].unicode();
				if (g == u':'
					|| g == u'='
					|| g == u'!'
					|| g == u'>'
					|| g == u')') {
					break;
				}
				++i;
			}
			continue;
		}
		if (ch >= 0x20 && !IsRegexMetaChar(ch) && !IsDefaultProbeChar(ch)) {
			return ch;
		}
	}
	return u'0';
}

[[nodiscard]] bool IsRegexPotentiallyReDoS(
		const QString &patternText,
		bool caseInsensitive) {
	if (patternText.isEmpty()) {
		return false;
	}
	const auto icuPattern = icu::UnicodeString(
		false,
		reinterpret_cast<const UChar*>(patternText.constData()),
		static_cast<int32_t>(patternText.length()));
	const auto flags = UREGEX_MULTILINE
		| (caseInsensitive ? UREGEX_CASE_INSENSITIVE : 0);

	auto compileStatus = U_ZERO_ERROR;
	auto parseError = UParseError();
	const auto compiled = std::unique_ptr<icu::RegexPattern>(
		icu::RegexPattern::compile(
			icuPattern,
			flags,
			parseError,
			compileStatus));
	if (U_FAILURE(compileStatus) || !compiled) {
		return false;
	}

	struct ProbeSpec {
		char16_t repeatChar = 0;
		char16_t sentinel = 0;
	};
	struct ProbeResult {
		bool aborted = false;
		int64_t elapsedUs = 0;
	};

	const auto literalChar = ExtractProbeLiteralChar(patternText);
	const auto literalSentinel = (literalChar == u'!') ? u'?' : u'!';
	const auto probes = std::array<ProbeSpec, 3>{{
		{ u'a', u'!' },
		{ u'x', u'\n' },
		{ literalChar, literalSentinel },
	}};

	const auto runProbe = [&](const ProbeSpec &spec, int32_t repeatCount) {
		auto sample = QString(repeatCount + 1, QChar(spec.repeatChar));
		sample[repeatCount] = QChar(spec.sentinel);
		const auto icuInput = icu::UnicodeString(
			false,
			reinterpret_cast<const UChar*>(sample.constData()),
			static_cast<int32_t>(sample.length()));

		auto status = U_ZERO_ERROR;
		const auto matcher = std::unique_ptr<icu::RegexMatcher>(
			compiled->matcher(icuInput, status));
		if (U_FAILURE(status) || !matcher) {
			return ProbeResult();
		}
		matcher->setTimeLimit(kReDoSTimeLimitSteps, status);
		matcher->setStackLimit(kReDoSStackLimitBytes, status);
		if (U_FAILURE(status)) {
			return ProbeResult();
		}

		const auto started = std::chrono::steady_clock::now();
		[[maybe_unused]] const auto matched = matcher->find(status);
		const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - started).count();

		const auto aborted = (status == U_REGEX_TIME_OUT)
			|| (status == U_REGEX_STACK_OVERFLOW);
		return ProbeResult{
			.aborted = aborted,
			.elapsedUs = elapsed,
		};
	};

	for (const auto &spec : probes) {
		const auto small = runProbe(spec, kReDoSProbeSmallLen);
		if (small.aborted) {
			return true;
		}
		const auto large = runProbe(spec, kReDoSProbeLargeLen);
		if (large.aborted) {
			return true;
		}
		if (large.elapsedUs >= kReDoSMinBlowupUs
			&& large.elapsedUs > std::max<int64_t>(small.elapsedUs, 1) * 3) {
			return true;
		}
	}
	return false;
}

} // namespace

std::vector<char> generate_uuid_bytes() {
	// stolen somewhere from Internet
	std::random_device rd;
	std::mt19937 gen(rd());
	std::uniform_int_distribution<uint32_t> dist;

	std::vector<uint8_t> bytes(16);
	for (int i = 0; i < 16; i += 4) {
		uint32_t random_chunk = dist(gen);
		bytes[i] = random_chunk & 0xFF;
		bytes[i + 1] = (random_chunk >> 8) & 0xFF;
		bytes[i + 2] = (random_chunk >> 16) & 0xFF;
		bytes[i + 3] = (random_chunk >> 24) & 0xFF;
	}
	bytes[6] = (bytes[6] & 0x0F) | 0x40;
	bytes[8] = (bytes[8] & 0x3F) | 0x80;

	return std::vector<char>(bytes.begin(), bytes.end());
}

bool validateRegex(const icu::UnicodeString& pattern, std::string& errorMsg) {
	UErrorCode status = U_ZERO_ERROR;
	UParseError parseError;

	icu::RegexPattern* regexPattern = icu::RegexPattern::compile(
		pattern,
		0, // flags
		parseError,
		status
	);

	if (U_FAILURE(status)) {
		auto errorCodeNormalized = std::string(u_errorName(status));
		errorCodeNormalized = errorCodeNormalized.substr(8); // skip U_REGEX_
		std::ranges::transform(
			errorCodeNormalized,
			errorCodeNormalized.begin(),
			[](unsigned char c)
			{
				if (c == '_') {
					return std::tolower(' ');
				}
				return std::tolower(c);
			});
		errorCodeNormalized[0] = std::toupper(errorCodeNormalized[0]);
		errorMsg = errorCodeNormalized + " at " + std::to_string(parseError.offset);

		if (parseError.preContext[0] != 0 || parseError.postContext[0] != 0) {
			icu::UnicodeString pre(parseError.preContext);
			icu::UnicodeString post(parseError.postContext);
			std::string preStr, postStr;
			pre.toUTF8String(preStr);
			post.toUTF8String(postStr);
			errorMsg += " (near: '" + preStr + "' -> '" + postStr + "')";
		}

		delete regexPattern;
		return false;
	}

	delete regexPattern;
	return true;
}

not_null<Ui::SlideWrap<Ui::FlatLabel>*> AddError(
	not_null<Ui::VerticalLayout*> content,
	Ui::InputField *input) {

	std::string errorText;
	validateRegex(icu::UnicodeString::fromUTF8("("), errorText);

	const auto error = content->add(
		object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
			content,
			object_ptr<Ui::FlatLabel>(
				content,
				QString::fromStdString(errorText) + QString::fromStdString(errorText),
				st::settingLocalPasscodeError), st::settingsCheckboxPadding));
	error->hide(anim::type::instant);
	if (input) {
		input->changes() | rpl::on_next(
			[=]
			{
				error->hide(anim::type::normal);
			},
			input->lifetime());
	}
	return error;
};

void RegexEditBuilder(
	not_null<Ui::GenericBox*> box,
	RegexFilter *filter,
	const Fn<void(RegexFilter)> &onDone,
	std::optional<long long> dialogId,
	bool showToast
) {
	RegexFilter data;

	if (filter) {
		box->setTitle(showToast ? tr::ayu_RegexFiltersAdd() : tr::ayu_RegexFiltersEdit());
		data = *filter;
	} else {
		box->setTitle(tr::ayu_RegexFiltersAdd());
		data.enabled = true;
		data.caseInsensitive = true;
		data.reversed = false;
	}

	const auto regexValue = box->addRow(
		object_ptr<Ui::InputField>(
			box->verticalLayout(),
			st::windowFilterNameInput,
			Ui::InputField::Mode::MultiLine,
			tr::ayu_RegexFiltersPlaceholder()),
		st::markdownLinkFieldPadding);
	const auto errorText = AddError(box->verticalLayout(), regexValue);
	const auto enabled = box->addRow(
		object_ptr<Ui::Checkbox>(
			box,
			tr::ayu_EnableExpression(tr::now),
			data.enabled,
			st::defaultBoxCheckbox),
		st::settingsCheckboxPadding);
	const auto caseInsensitive = box->addRow(
		object_ptr<Ui::Checkbox>(
			box,
			tr::ayu_CaseInsensitiveExpression(tr::now),
			data.caseInsensitive,
			st::defaultBoxCheckbox),
		st::settingsCheckboxPadding);
	const auto reversed = box->addRow(
		object_ptr<Ui::Checkbox>(
			box,
			tr::ayu_ReversedExpression(tr::now),
			data.reversed,
			st::defaultBoxCheckbox),
		st::settingsCheckboxPadding);

	regexValue->setText(QString::fromStdString(data.text));

	const auto weakBox = QPointer<Ui::GenericBox>(box.get());
	const auto commitSave = [=](RegexFilter newFilter) {
		if (weakBox) {
			weakBox->closeBox();
		}

		crl::async([=] {
			AyuDatabase::addRegexFilter(newFilter);
			FiltersCacheController::rebuildCache();

			crl::on_main([=] {
				if (onDone) {
					onDone(newFilter);
				}
				FiltersCacheController::fireUpdate();

				if (showToast) {
					auto config = Ui::Toast::Config{
						.text = tr::ayu_RegexFilterBulletinText(
							tr::now,
							tr::rich),
						.adaptive = true,
					};
					if (dialogId.has_value()) {
						Ayu::Ui::ShowToastWithAction(
							std::move(config),
							tr::ayu_RegexFilterBulletinAction(tr::now),
							[=]() mutable {
								newFilter.dialogId = dialogId;

								AyuDatabase::updateRegexFilter(newFilter);
								FiltersCacheController::rebuildCache();
								FiltersCacheController::fireUpdate();
							});
					} else {
						Ui::Toast::Show(std::move(config));
					}
				}
			});
		});
	};

	auto saveAndClose = [=, id = data.id] {
		const auto text = regexValue->getTextWithTags().text;
		if (text.isEmpty()) {
			return;
		}

		std::string error;
		if (!validateRegex(icu::UnicodeString::fromUTF8(text.toStdString()), error)) {
			errorText->entity()->setText(QString::fromStdString(error));
			errorText->show(anim::type::normal);
			return;
		}

		RegexFilter newFilter;
		newFilter.text = text.toStdString();
		newFilter.enabled = enabled->checked();
		newFilter.caseInsensitive = caseInsensitive->checked();
		newFilter.reversed = reversed->checked();

		if (!showToast && dialogId.has_value()) {
			newFilter.dialogId = dialogId;
		}

		if (!id.empty()) {
			newFilter.id = id;
		} else {
			newFilter.id = generate_uuid_bytes();
		}

		if (IsRegexPotentiallyReDoS(text, newFilter.caseInsensitive)) {
			box->getDelegate()->show(Ui::MakeConfirmBox({
				.text = tr::ayu_RegexReDoSWarning(),
				.confirmed = [=](Fn<void()> &&close) {
					close();
					commitSave(newFilter);
				},
				.confirmText = tr::lng_settings_save(),
				.cancelText = tr::lng_cancel(),
				.confirmStyle = &st::attentionBoxButton,
			}));
			return;
		}

		commitSave(std::move(newFilter));
	};

	regexValue->submits() | rpl::on_next(saveAndClose, regexValue->lifetime());
	box->addButton(tr::lng_settings_save(), saveAndClose);
	box->addButton(tr::lng_cancel(),
				   [=]
				   {
					   box->closeBox();
				   });
	box->setFocusCallback([=] {
		regexValue->setFocusFast();
	});

	errorText->entity()->resizeToWidth(box->width());
	errorText->resizeToWidth(box->width());
}

object_ptr<Ui::GenericBox> RegexEditBox(RegexFilter *filter,
										const Fn<void(RegexFilter)> &onDone,
										std::optional<long long> dialogId,
										bool showToast) {
	return Box(RegexEditBuilder, filter, onDone, dialogId, showToast);
}

} // namespace Settings

// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/boxes/link_preview_rules_box.h"

#include "ayu/features/url_hygiene/url_hygiene.h"
#include "ayu/ayu_settings.h"
#include "lang/lang_keys.h"
#include "ui/layers/show.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/vertical_list.h"
#include "window/window_session_controller.h"

#include "styles/style_boxes.h"
#include "styles/style_layers.h"

namespace AyuUi {
namespace {

constexpr auto kMaxRulesLength = 16 * 1024;

} // namespace

LinkPreviewRulesBox::LinkPreviewRulesBox(QWidget*) {
}

void LinkPreviewRulesBox::prepare() {
	setTitle(tr::ayu_LinkPreviewRulesTitle());

	const auto content = setInnerWidget(
		object_ptr<Ui::VerticalLayout>(this));

	content->add(
		object_ptr<Ui::FlatLabel>(
			content,
			tr::ayu_LinkPreviewRulesHint(),
			st::boxDividerLabel),
		st::boxRowPadding);

	Ui::AddSkip(content);

	_editor = content->add(
		object_ptr<Ui::InputField>(
			content,
			st::supportInfoField,
			Ui::InputField::Mode::MultiLine,
			rpl::producer<QString>(),
			Ayu::UrlHygiene::formatRulesForEditor(
				AyuSettings::getInstance().linkPreviewRules())),
		st::markdownLinkFieldPadding);
	_editor->setMaxLength(kMaxRulesLength);
	_editor->setSubmitSettings(Ui::InputField::SubmitSettings::None);
	_editor->setInputMethodHints(
		Qt::ImhNoAutoUppercase | Qt::ImhNoPredictiveText);

	_error = content->add(
		object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
			content,
			object_ptr<Ui::FlatLabel>(
				content,
				QString(),
				st::changePhoneError),
			st::boxRowPadding));
	_error->hide(anim::type::instant);

	Ui::AddSkip(content);

	_editor->changes(
	) | rpl::on_next([=] {
		if (_error) {
			_error->hide(anim::type::normal);
		}
	}, _editor->lifetime());
	_editor->cancelled(
	) | rpl::on_next([=] {
		closeBox();
	}, _editor->lifetime());

	addLeftButton(tr::ayu_LinkPreviewRulesReset(), [=] {
		resetDefaults();
	});
	addButton(tr::lng_settings_save(), [=] {
		save();
	});
	addButton(tr::lng_cancel(), [=] {
		closeBox();
	});

	setDimensionsToContent(st::boxWideWidth, content);
}

void LinkPreviewRulesBox::setInnerFocus() {
	if (_editor) {
		_editor->setFocusFast();
	}
}

void LinkPreviewRulesBox::resetDefaults() {
	if (_error) {
		_error->hide(anim::type::normal);
	}
	if (_editor) {
		_editor->setText(Ayu::UrlHygiene::formatRulesForEditor(
			AyuSettings::defaultLinkPreviewRules()));
		_editor->setFocus();
	}
}

void LinkPreviewRulesBox::save() {
	if (!_editor) {
		return;
	}
	auto parsed = Ayu::UrlHygiene::parseRulesFromEditor(
		_editor->getLastText());
	if (!parsed.ok) {
		showError(tr::ayu_LinkPreviewRulesInvalid(
			tr::now,
			lt_line,
			QString::number(parsed.errorLine)));
		return;
	}
	AyuSettings::getInstance().setLinkPreviewRules(std::move(parsed.rules));
	uiShow()->showToast(tr::ayu_LinkPreviewRulesSaved(tr::now));
	closeBox();
}

void LinkPreviewRulesBox::showError(const QString &text) {
	if (_error) {
		_error->entity()->setText(text);
		_error->show(anim::type::normal);
	}
	if (_editor) {
		_editor->showError();
		_editor->setFocus();
	}
}

void ShowLinkPreviewRulesBox(
		not_null<Window::SessionController*> controller) {
	controller->show(Box<LinkPreviewRulesBox>());
}

} // namespace AyuUi

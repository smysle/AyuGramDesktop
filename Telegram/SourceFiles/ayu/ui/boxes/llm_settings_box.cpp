// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/boxes/llm_settings_box.h"

#include "ayu/features/translator/implementations/llm.h"
#include "ayu/features/translator/ayu_translator.h"
#include "ayu/ayu_secrets.h"
#include "lang/lang_keys.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/rp_widget.h"
#include "ui/vertical_list.h"
#include "window/window_session_controller.h"

#include <algorithm>
#include <memory>
#include <vector>

#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

namespace AyuUi {
namespace {

constexpr auto kDefaultTemperature = 0.3;

[[nodiscard]] not_null<Ui::PasswordInput*> AddPasswordRow(
		not_null<Ui::VerticalLayout*> container,
		rpl::producer<QString> placeholder,
		const QString &value) {
	auto wrap = object_ptr<Ui::RpWidget>(container);
	const auto rawWrap = wrap.data();
	const auto field = Ui::CreateChild<Ui::PasswordInput>(
		rawWrap,
		st::defaultInputField,
		std::move(placeholder),
		value);
	field->move(0, 0);
	field->heightValue(
	) | rpl::on_next([=](int height) {
		rawWrap->resize(rawWrap->width(), height);
	}, field->lifetime());
	rawWrap->widthValue(
	) | rpl::on_next([=](int width) {
		field->resize(width, field->height());
	}, field->lifetime());
	container->add(std::move(wrap), st::boxRowPadding);
	return field;
}

[[nodiscard]] bool ParseTemperatureValue(const QString &raw, double &out) {
	auto text = raw.trimmed();
	if (text.isEmpty()) {
		out = kDefaultTemperature;
		return true;
	}
	text.replace(QChar(','), QChar('.'));
	auto ok = false;
	const auto parsed = text.toDouble(&ok);
	if (!ok || !(parsed >= 0.0) || !(parsed <= 2.0)) {
		return false;
	}
	out = parsed;
	return true;
}

[[nodiscard]] QString DefaultUrlForFormat(LlmApiFormat format) {
	switch (format) {
	case LlmApiFormat::OpenAiChat:
	case LlmApiFormat::OpenAiResponses:
		return u"https://api.openai.com/v1"_q;
	case LlmApiFormat::Anthropic:
		return u"https://api.anthropic.com/v1"_q;
	case LlmApiFormat::Custom:
		break;
	}
	return QString();
}

} // namespace

LlmSettingsBox::LlmSettingsBox(QWidget*) {
}

void LlmSettingsBox::prepare() {
	setupContent();
}

void LlmSettingsBox::setInnerFocus() {
	if (_llmUrlField) {
		_llmUrlField->setFocusFast();
	}
}

void LlmSettingsBox::setupContent() {
	setTitle(tr::ayu_LlmSettingsTitle());

	const auto container = setInnerWidget(
		object_ptr<Ui::VerticalLayout>(this));

	setupLlmSection(container);

	Ui::AddSkip(container);
	Ui::AddDivider(container);
	Ui::AddSkip(container);

	setupDeepLSection(container);

	Ui::AddSkip(container);
	Ui::AddDividerText(container, tr::ayu_SecretsStorageNote());

	addButton(tr::lng_settings_save(), [=] {
		save();
	});
	addButton(tr::lng_cancel(), [=] {
		closeBox();
	});

	setDimensionsToContent(st::boxWideWidth, container);
}

void LlmSettingsBox::setupLlmSection(not_null<Ui::VerticalLayout*> container) {
	const auto &settings = AyuSettings::getInstance();
	_llmFormat = settings.llmApiFormat();

	Ui::AddSubsectionTitle(container, tr::ayu_TranslationProviderLlm());
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, tr::ayu_LlmApiFormat());

	const auto formatGroup = std::make_shared<Ui::RadioenumGroup<LlmApiFormat>>(
		_llmFormat);
	const auto addFormatOption = [&](LlmApiFormat value, const QString &label) {
		container->add(
			object_ptr<Ui::Radioenum<LlmApiFormat>>(
				container,
				formatGroup,
				value,
				label,
				st::defaultBoxCheckbox),
			st::settingsSendTypePadding);
	};
	addFormatOption(
		LlmApiFormat::OpenAiChat,
		tr::ayu_LlmApiFormatOpenAiChat(tr::now));
	addFormatOption(
		LlmApiFormat::OpenAiResponses,
		tr::ayu_LlmApiFormatOpenAiResponses(tr::now));
	addFormatOption(
		LlmApiFormat::Anthropic,
		tr::ayu_LlmApiFormatAnthropic(tr::now));
	addFormatOption(
		LlmApiFormat::Custom,
		tr::ayu_LlmApiFormatCustom(tr::now));

	Ui::AddSkip(container);

	const auto wireInput = [&](
			not_null<Ui::InputField*> field,
			bool submitOnEnter) {
		field->cancelled(
		) | rpl::on_next([=] {
			closeBox();
		}, field->lifetime());
		if (submitOnEnter) {
			field->submits(
			) | rpl::on_next([=] {
				save();
			}, field->lifetime());
		}
	};

	_llmUrlField = container->add(
		object_ptr<Ui::InputField>(
			container,
			st::defaultInputField,
			Ui::InputField::Mode::SingleLine,
			tr::ayu_LlmApiUrl(),
			settings.llmApiUrl()),
		st::boxRowPadding);
	_llmUrlField->setInputMethodHints(
		Qt::ImhUrlCharactersOnly
		| Qt::ImhNoAutoUppercase
		| Qt::ImhNoPredictiveText);
	wireInput(_llmUrlField, true);

	formatGroup->setChangedCallback([=](LlmApiFormat value) {
		const auto prevDefault = DefaultUrlForFormat(_llmFormat);
		const auto nextDefault = DefaultUrlForFormat(value);
		_llmFormat = value;
		if (_llmUrlField && !nextDefault.isEmpty()) {
			const auto currentUrl = _llmUrlField->getLastText().trimmed();
			if (currentUrl.isEmpty() || (currentUrl == prevDefault)) {
				_llmUrlField->setText(nextDefault);
			}
		}
	});

	Ui::AddSkip(container);

	_llmModelField = container->add(
		object_ptr<Ui::InputField>(
			container,
			st::defaultInputField,
			Ui::InputField::Mode::SingleLine,
			tr::ayu_LlmModel(),
			settings.llmModel()),
		st::boxRowPadding);
	_llmModelField->setInputMethodHints(
		Qt::ImhNoAutoUppercase | Qt::ImhNoPredictiveText);
	wireInput(_llmModelField, true);

	Ui::AddSkip(container);

	_fetchModelsButton = container->add(
		object_ptr<Ui::RoundButton>(
			container,
			tr::ayu_LlmFetchModels(),
			st::defaultLightButton),
		st::boxRowPadding,
		style::al_justify);
	_fetchModelsButton->setClickedCallback([=] {
		fetchModels();
	});

	Ui::AddSkip(container);

	_llmKeysField = AddPasswordRow(
		container,
		tr::ayu_LlmApiKeys(),
		AyuSecrets::llmApiKeys());
	QObject::connect(
		_llmKeysField,
		&Ui::MaskedInputField::submitted,
		this,
		[=] { save(); });

	Ui::AddSkip(container);

	_llmTemperatureField = container->add(
		object_ptr<Ui::InputField>(
			container,
			st::defaultInputField,
			Ui::InputField::Mode::SingleLine,
			tr::ayu_LlmTemperature(),
			QString::number(settings.llmTemperature(), 'g', 3)),
		st::boxRowPadding);
	_llmTemperatureField->setInputMethodHints(
		Qt::ImhFormattedNumbersOnly | Qt::ImhNoPredictiveText);
	wireInput(_llmTemperatureField, true);

	Ui::AddSkip(container);

	_llmPromptField = container->add(
		object_ptr<Ui::InputField>(
			container,
			st::newGroupDescription,
			Ui::InputField::Mode::MultiLine,
			tr::ayu_LlmSystemPrompt(),
			settings.llmSystemPrompt()),
		st::boxRowPadding);
	_llmPromptField->setSubmitSettings(Ui::InputField::SubmitSettings::None);
	wireInput(_llmPromptField, false);

	Ui::AddSkip(container);

	_llmUseContextCheckbox = container->add(
		object_ptr<Ui::Checkbox>(
			container,
			tr::ayu_LlmUseContext(),
			settings.llmUseContext(),
			st::defaultBoxCheckbox),
		st::boxRowPadding);

	Ui::AddSkip(container);

	_testConnectionButton = container->add(
		object_ptr<Ui::RoundButton>(
			container,
			tr::ayu_LlmTestConnection(),
			st::defaultLightButton),
		st::boxRowPadding,
		style::al_justify);
	_testConnectionButton->setClickedCallback([=] {
		testConnection();
	});

	_statusWrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
			container,
			object_ptr<Ui::FlatLabel>(
				container,
				st::boxDividerLabel),
			style::margins(
				st::boxRowPadding.left(),
				st::defaultVerticalListSkip,
				st::boxRowPadding.right(),
				0)));
	_statusWrap->hide(anim::type::instant);
}

void LlmSettingsBox::setupDeepLSection(not_null<Ui::VerticalLayout*> container) {
	const auto &settings = AyuSettings::getInstance();
	_deepLMode = settings.deepLMode();
	_deepLFormality = settings.deepLFormality();

	Ui::AddSubsectionTitle(container, tr::ayu_TranslationProviderDeepL());
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, tr::ayu_DeepLMode());

	const auto modeGroup = std::make_shared<Ui::RadioenumGroup<DeepLMode>>(
		_deepLMode);
	const auto addModeOption = [&](DeepLMode value, const QString &label) {
		container->add(
			object_ptr<Ui::Radioenum<DeepLMode>>(
				container,
				modeGroup,
				value,
				label,
				st::defaultBoxCheckbox),
			st::settingsSendTypePadding);
	};
	addModeOption(DeepLMode::Free, tr::ayu_DeepLModeFree(tr::now));
	addModeOption(DeepLMode::Pro, tr::ayu_DeepLModePro(tr::now));
	addModeOption(DeepLMode::DeepLX, tr::ayu_DeepLModeDeepLX(tr::now));

	Ui::AddSkip(container);

	_deepLxUrlWrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	_deepLxUrlField = _deepLxUrlWrap->entity()->add(
		object_ptr<Ui::InputField>(
			_deepLxUrlWrap->entity(),
			st::defaultInputField,
			Ui::InputField::Mode::SingleLine,
			tr::ayu_DeepLxCustomApi(),
			settings.deepLxCustomApi()),
		st::boxRowPadding);
	_deepLxUrlField->setInputMethodHints(
		Qt::ImhUrlCharactersOnly
		| Qt::ImhNoAutoUppercase
		| Qt::ImhNoPredictiveText);
	_deepLxUrlField->cancelled(
	) | rpl::on_next([=] {
		closeBox();
	}, _deepLxUrlField->lifetime());
	_deepLxUrlField->submits(
	) | rpl::on_next([=] {
		save();
	}, _deepLxUrlField->lifetime());
	Ui::AddSkip(_deepLxUrlWrap->entity());
	if (_deepLMode != DeepLMode::DeepLX) {
		_deepLxUrlWrap->hide(anim::type::instant);
	}

	modeGroup->setChangedCallback([=](DeepLMode value) {
		_deepLMode = value;
		if (_deepLxUrlWrap) {
			_deepLxUrlWrap->toggle(
				(value == DeepLMode::DeepLX),
				anim::type::normal);
		}
	});

	Ui::AddSubsectionTitle(container, tr::ayu_DeepLFormality());

	const auto formalityGroup
		= std::make_shared<Ui::RadioenumGroup<DeepLFormality>>(
			_deepLFormality);
	const auto addFormalityOption = [&](
			DeepLFormality value,
			const QString &label) {
		container->add(
			object_ptr<Ui::Radioenum<DeepLFormality>>(
				container,
				formalityGroup,
				value,
				label,
				st::defaultBoxCheckbox),
			st::settingsSendTypePadding);
	};
	addFormalityOption(
		DeepLFormality::Default,
		tr::ayu_DeepLFormalityDefault(tr::now));
	addFormalityOption(
		DeepLFormality::More,
		tr::ayu_DeepLFormalityMore(tr::now));
	addFormalityOption(
		DeepLFormality::Less,
		tr::ayu_DeepLFormalityLess(tr::now));

	formalityGroup->setChangedCallback([=](DeepLFormality value) {
		_deepLFormality = value;
	});

	Ui::AddSkip(container);

	_deepLKeyField = AddPasswordRow(
		container,
		tr::ayu_DeepLApiKey(),
		AyuSecrets::deepLApiKey());
	QObject::connect(
		_deepLKeyField,
		&Ui::MaskedInputField::submitted,
		this,
		[=] { save(); });
}

void LlmSettingsBox::showStatus(const QString &text) {
	if (_statusWrap) {
		_statusWrap->entity()->setText(text);
		_statusWrap->toggle(!text.isEmpty(), anim::type::normal);
	}
	if (!text.isEmpty()) {
		uiShow()->showToast(text);
	}
}

void LlmSettingsBox::fetchModels() {
	if (_fetchingModels) {
		return;
	}
	_fetchingModels = true;
	if (_fetchModelsButton) {
		_fetchModelsButton->setDisabled(true);
	}

	auto temp = kDefaultTemperature;
	if (!ParseTemperatureValue(_llmTemperatureField->getLastText(), temp)) {
		temp = kDefaultTemperature;
	}
	const auto config = Ayu::Translator::LlmTranslator::RequestConfig{
		.apiFormat = _llmFormat,
		.apiUrl = _llmUrlField->getLastText().trimmed(),
		.model = _llmModelField->getLastText().trimmed(),
		.apiKeys = _llmKeysField->getLastText(),
		.systemPrompt = _llmPromptField->getLastText(),
		.temperature = temp,
	};

	Ayu::Translator::LlmTranslator::instance().fetchModels(
		config,
		crl::guard(this, [=](std::vector<QString> models) {
			_fetchingModels = false;
			if (_fetchModelsButton) {
				_fetchModelsButton->setDisabled(false);
			}
			if (models.empty()) {
				showStatus(tr::ayu_LlmFetchModelsFailed(tr::now));
				return;
			}
			if (models.size() == 1) {
				if (_llmModelField) {
					_llmModelField->setText(models.front());
				}
				showStatus(models.front());
				return;
			}
			const auto currentModel = _llmModelField
				? _llmModelField->getLastText().trimmed()
				: QString();
			const auto it = std::find(
				models.begin(),
				models.end(),
				currentModel);
			const auto initialIndex = (it != models.end())
				? int(it - models.begin())
				: 0;
			uiShow()->showBox(Box([=](not_null<Ui::GenericBox*> chooser) {
				SingleChoiceBox(chooser, {
					.title = tr::ayu_LlmModel(),
					.options = models,
					.initialSelection = initialIndex,
					.callback = crl::guard(this, [=](int index) {
						if ((index >= 0)
							&& (index < int(models.size()))
							&& _llmModelField) {
							_llmModelField->setText(models[index]);
						}
					}),
				});
			}));
		}),
		crl::guard(this, [=](QString error) {
			_fetchingModels = false;
			if (_fetchModelsButton) {
				_fetchModelsButton->setDisabled(false);
			}
			const auto message = error.isEmpty()
				? tr::ayu_LlmFetchModelsFailed(tr::now)
				: (tr::ayu_LlmFetchModelsFailed(tr::now) + u" "_q + error);
			showStatus(message);
		}));
}

void LlmSettingsBox::testConnection() {
	if (_testingConnection) {
		return;
	}
	auto temp = kDefaultTemperature;
	if (!ParseTemperatureValue(_llmTemperatureField->getLastText(), temp)) {
		_llmTemperatureField->setFocus();
		_llmTemperatureField->showError();
		return;
	}

	_testingConnection = true;
	if (_testConnectionButton) {
		_testConnectionButton->setDisabled(true);
	}

	const auto config = Ayu::Translator::LlmTranslator::RequestConfig{
		.apiFormat = _llmFormat,
		.apiUrl = _llmUrlField->getLastText().trimmed(),
		.model = _llmModelField->getLastText().trimmed(),
		.apiKeys = _llmKeysField->getLastText(),
		.systemPrompt = _llmPromptField->getLastText(),
		.temperature = temp,
	};

	Ayu::Translator::LlmTranslator::instance().testConnection(
		config,
		crl::guard(this, [=](QString snippet) {
			_testingConnection = false;
			if (_testConnectionButton) {
				_testConnectionButton->setDisabled(false);
			}
			const auto message = tr::ayu_LlmTestSuccess(
				tr::now,
				lt_result,
				snippet);
			showStatus(message);
		}),
		crl::guard(this, [=](QString error) {
			_testingConnection = false;
			if (_testConnectionButton) {
				_testConnectionButton->setDisabled(false);
			}
			const auto message = error.isEmpty()
				? tr::ayu_LlmTestFailed(tr::now)
				: (tr::ayu_LlmTestFailed(tr::now) + u" "_q + error);
			showStatus(message);
		}));
}

void LlmSettingsBox::save() {
	auto temperature = kDefaultTemperature;
	if (!ParseTemperatureValue(_llmTemperatureField->getLastText(), temperature)) {
		_llmTemperatureField->setFocus();
		_llmTemperatureField->showError();
		return;
	}

	auto &settings = AyuSettings::getInstance();
	settings.setLlmApiFormat(_llmFormat);
	settings.setLlmApiUrl(_llmUrlField->getLastText().trimmed());
	settings.setLlmModel(_llmModelField->getLastText().trimmed());
	settings.setLlmTemperature(temperature);
	settings.setLlmSystemPrompt(_llmPromptField->getLastText());
	settings.setLlmUseContext(_llmUseContextCheckbox->checked());

	settings.setDeepLMode(_deepLMode);
	settings.setDeepLFormality(_deepLFormality);
	settings.setDeepLxCustomApi(_deepLxUrlField->getLastText().trimmed());

	AyuSecrets::setLlmApiKeys(_llmKeysField->getLastText());
	AyuSecrets::setDeepLApiKey(_deepLKeyField->getLastText());

	Ayu::Translator::TranslateManager::resetCache();
	closeBox();
}

void ShowTranslatorSettingsBox(
		not_null<Window::SessionController*> controller) {
	controller->show(Box<LlmSettingsBox>());
}

} // namespace AyuUi

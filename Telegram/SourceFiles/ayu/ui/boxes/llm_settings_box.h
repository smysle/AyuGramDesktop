// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/ayu_settings.h"
#include "ui/layers/box_content.h"

namespace Ui {
class Checkbox;
class FlatLabel;
class InputField;
class PasswordInput;
class RoundButton;
class VerticalLayout;
template <typename Widget>
class SlideWrap;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace AyuUi {

class LlmSettingsBox final : public Ui::BoxContent {
public:
	explicit LlmSettingsBox(QWidget *parent);

protected:
	void prepare() override;
	void setInnerFocus() override;

private:
	void setupContent();
	void setupLlmSection(not_null<Ui::VerticalLayout*> container);
	void setupDeepLSection(not_null<Ui::VerticalLayout*> container);
	void showStatus(const QString &text);
	void fetchModels();
	void testConnection();
	void save();

	LlmApiFormat _llmFormat = LlmApiFormat::OpenAiChat;
	DeepLMode _deepLMode = DeepLMode::Free;
	DeepLFormality _deepLFormality = DeepLFormality::Default;

	Ui::InputField *_llmUrlField = nullptr;
	Ui::InputField *_llmModelField = nullptr;
	Ui::PasswordInput *_llmKeysField = nullptr;
	Ui::InputField *_llmTemperatureField = nullptr;
	Ui::InputField *_llmPromptField = nullptr;
	Ui::Checkbox *_llmUseContextCheckbox = nullptr;
	Ui::RoundButton *_fetchModelsButton = nullptr;
	Ui::RoundButton *_testConnectionButton = nullptr;
	Ui::SlideWrap<Ui::FlatLabel> *_statusWrap = nullptr;

	Ui::PasswordInput *_deepLKeyField = nullptr;
	Ui::SlideWrap<Ui::VerticalLayout> *_deepLxUrlWrap = nullptr;
	Ui::InputField *_deepLxUrlField = nullptr;

	bool _fetchingModels = false;
	bool _testingConnection = false;

};

void ShowTranslatorSettingsBox(
	not_null<Window::SessionController*> controller);

} // namespace AyuUi

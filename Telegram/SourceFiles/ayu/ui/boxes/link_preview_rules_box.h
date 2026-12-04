// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ui/layers/box_content.h"

namespace Ui {
class FlatLabel;
class InputField;
template <typename Widget>
class SlideWrap;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace AyuUi {

class LinkPreviewRulesBox final : public Ui::BoxContent {
public:
	explicit LinkPreviewRulesBox(QWidget *parent);

protected:
	void prepare() override;
	void setInnerFocus() override;

private:
	void resetDefaults();
	void save();
	void showError(const QString &text);

	Ui::InputField *_editor = nullptr;
	Ui::SlideWrap<Ui::FlatLabel> *_error = nullptr;

};

void ShowLinkPreviewRulesBox(
	not_null<Window::SessionController*> controller);

} // namespace AyuUi

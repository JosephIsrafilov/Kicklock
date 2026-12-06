#include "KickLockV2LookAndFeel.h"

namespace kicklock::ui::v2
{
namespace
{
juce::Colour rgb(juce::uint32 value) { return juce::Colour(0xff000000u | value); }
}

juce::Font font(float height, bool bold)
{
    return juce::Font(juce::FontOptions(height, bold ? juce::Font::bold : juce::Font::plain));
}

void panel(juce::Graphics& g, juce::Rectangle<float> bounds, const Palette& p, float radius)
{
    g.setColour(p.panel);
    g.fillRoundedRectangle(bounds, radius);
    g.setColour(p.border);
    g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1);
}

void text(juce::Graphics& g, const juce::String& value, juce::Rectangle<int> bounds, juce::Colour colour,
          float height, juce::Justification alignment, bool bold)
{
    g.setColour(colour);
    g.setFont(font(height, bold));
    g.drawText(value, bounds, alignment, false);
}

KickLockV2LookAndFeel::KickLockV2LookAndFeel() { setLight(false); }

void KickLockV2LookAndFeel::setLight(bool light)
{
    palette = light ? Palette{rgb(0xf4f6fa), rgb(0xffffff), rgb(0xd5dce6), rgb(0x1a202c), rgb(0x4b5b70),
        rgb(0xe03e47), rgb(0x1a202c), rgb(0x65758d), rgb(0x0066ad), rgb(0x2e8bff), rgb(0xc4223d),
        rgb(0x087d91), rgb(0x936006), rgb(0x087b68)}
        : Palette{rgb(0x111318), rgb(0x181b22), rgb(0x262b36), rgb(0xeef2f7), rgb(0x8a94a6),
        rgb(0xff5a5f), rgb(0xf3f5f8), rgb(0x8b95a7), rgb(0x7cc6fe), rgb(0x2e8bff), rgb(0xff4d5a),
        rgb(0x22d3ee), rgb(0xf59e0b), rgb(0x44d5ad)};
    const auto& p = palette;
    setColour(juce::TextButton::textColourOffId, p.muted);
    setColour(juce::TextButton::textColourOnId, p.accent);
    setColour(juce::ComboBox::backgroundColourId, p.background);
    setColour(juce::ComboBox::textColourId, p.text);
    setColour(juce::ComboBox::arrowColourId, p.muted);
    setColour(juce::ComboBox::outlineColourId, p.border);
    setColour(juce::ComboBox::focusedOutlineColourId, p.accent);
    setColour(juce::PopupMenu::backgroundColourId, p.panel);
    setColour(juce::PopupMenu::textColourId, p.text);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, p.accent.withAlpha(0.18f));
    setColour(juce::PopupMenu::highlightedTextColourId, p.text);
    setColour(juce::Slider::textBoxTextColourId, p.text);
    setColour(juce::Slider::textBoxBackgroundColourId, p.panel);
    setColour(juce::Slider::textBoxOutlineColourId, p.border);
    setColour(juce::Label::textColourId, p.text);
    setColour(juce::Label::textWhenEditingColourId, p.text);
    setColour(juce::TextEditor::textColourId, p.text);
    setColour(juce::TextEditor::backgroundColourId, p.background);
    setColour(juce::TextEditor::focusedOutlineColourId, p.accent);
    setColour(juce::TooltipWindow::backgroundColourId, p.panel);
    setColour(juce::TooltipWindow::outlineColourId, p.border);
    setColour(juce::TooltipWindow::textColourId, p.text);
}

juce::Font KickLockV2LookAndFeel::getTextButtonFont(juce::TextButton&, int) { return font(11.5f, true); }
juce::Font KickLockV2LookAndFeel::getComboBoxFont(juce::ComboBox&) { return font(11.5f, true); }

void KickLockV2LookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    juce::LookAndFeel_V4::positionComboBoxText(box, label);
    if (box.getName() == "UI Scale")
    {
        // Keep the JUCE chevron at the right and reserve the rest for "175%".
        label.setBounds(1, 1, box.getWidth() - 28, box.getHeight() - 2);
        label.setBorderSize({1, 3, 1, 1});
    }
}

void KickLockV2LookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                                bool hover, bool down)
{
    const auto& p = palette;
    const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    const bool selected = button.getToggleState();
    auto fill = p.background.interpolatedWith(p.accent, selected ? 0.13f : 0.025f);
    if (hover || down)
        fill = fill.interpolatedWith(p.accent, down ? 0.21f : 0.09f);
    g.setColour(fill);
    g.fillRoundedRectangle(bounds, 4);
    g.setColour(selected || button.hasKeyboardFocus(false) ? p.accent.withAlpha(0.65f) : p.border);
    g.drawRoundedRectangle(bounds, 4, 1);
}

void KickLockV2LookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float value,
                                            float start, float end, juce::Slider&)
{
    const auto& p = palette;
    const auto bounds = juce::Rectangle<float>(float(x), float(y), float(w), float(h));
    const auto centre = bounds.getCentre();
    const auto radius = juce::jmax(2.f, juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f - 5);
    const auto angle = juce::jmap(value, start, end);
    const auto circle = juce::Rectangle<float>(radius * 1.52f, radius * 1.52f).withCentre(centre);
    g.setGradientFill(juce::ColourGradient(p.panel.interpolatedWith(p.text, 0.08f), circle.getTopLeft(),
                                          p.background, circle.getBottomRight(), false));
    g.fillEllipse(circle);
    g.setColour(p.border);
    g.drawEllipse(circle, 1);
    juce::Path track, active;
    track.addCentredArc(centre.x, centre.y, radius, radius, 0, start, end, true);
    g.strokePath(track, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    if (value > 0)
    {
        active.addCentredArc(centre.x, centre.y, radius, radius, 0, start, angle, true);
        g.setColour(p.accent);
        g.strokePath(active, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    const juce::Point<float> direction {std::sin(angle), -std::cos(angle)};
    g.setColour(p.text);
    g.drawLine({centre + direction * (radius * 0.34f), centre + direction * (radius * 0.64f)}, 2);
}
}

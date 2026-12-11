#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class PerformanceButton final : public juce::TextButton
{
public:
    enum class Icon { record, play, stop, speaker, metronome };

    PerformanceButton(Icon glyph, const juce::String& label) : TextButton(label), icon(glyph)
    {
        setTooltip(label);
    }

    void setIcon(Icon glyph)
    {
        if (icon != glyph)
        {
            icon = glyph;
            repaint();
        }
    }

    void setActionLabel(const juce::String& label)
    {
        if (getButtonText() != label)
        {
            setButtonText(label);
            setTooltip(label);
        }
    }

    void paintButton(juce::Graphics& graphics, bool highlighted, bool down) override
    {
        const auto enabled = isEnabled();
        const auto active = getToggleState();
        auto& appearance = getLookAndFeel();
        appearance.drawButtonBackground(graphics, *this, findColour(active ? buttonOnColourId : buttonColourId),
                                        highlighted, down);

        const auto area = getLocalBounds().toFloat();
        const auto size = juce::jmin(34.0f, juce::jmin(area.getWidth(), area.getHeight()) * 0.57f);
        const juce::Graphics::ScopedSaveState saved(graphics);
        graphics.addTransform(juce::AffineTransform::scale(size / 24.0f)
            .translated(area.getCentreX() - size * 0.5f, area.getCentreY() - size * 0.5f));
        const auto foreground = juce::Colour(0xffe6f2f3).withAlpha(enabled ? 1.0f : 0.38f);
        graphics.setColour(foreground);

        const juce::PathStrokeType stroke(1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        juce::Path shape;
        switch (icon)
        {
            case Icon::record:
                if (active)
                {
                    graphics.drawEllipse(2.5f, 2.5f, 19.0f, 19.0f, 1.5f);
                    graphics.fillRoundedRectangle(8.0f, 8.0f, 8.0f, 8.0f, 1.0f);
                }
                else
                {
                    graphics.setColour(juce::Colour(0xffff796f).withAlpha(enabled ? 1.0f : 0.38f));
                    graphics.fillEllipse(4.0f, 4.0f, 16.0f, 16.0f);
                }
                break;
            case Icon::play:
                shape.addTriangle(6.0f, 3.3f, 6.0f, 20.7f, 21.0f, 12.0f);
                graphics.fillPath(shape);
                break;
            case Icon::stop:
                graphics.fillRoundedRectangle(4.5f, 4.5f, 15.0f, 15.0f, 1.7f);
                break;
            case Icon::speaker:
                shape.startNewSubPath(2.8f, 9.0f);
                shape.lineTo(6.5f, 9.0f);
                shape.lineTo(11.6f, 4.7f);
                shape.lineTo(11.6f, 19.3f);
                shape.lineTo(6.5f, 15.0f);
                shape.lineTo(2.8f, 15.0f);
                shape.closeSubPath();
                graphics.fillPath(shape);
                shape.clear();
                if (active)
                {
                    shape.startNewSubPath(15.2f, 9.2f);
                    shape.lineTo(21.2f, 14.8f);
                    shape.startNewSubPath(21.2f, 9.2f);
                    shape.lineTo(15.2f, 14.8f);
                }
                else
                {
                    shape.startNewSubPath(15.2f, 8.5f);
                    shape.quadraticTo(18.5f, 12.0f, 15.2f, 15.5f);
                    shape.startNewSubPath(18.5f, 6.3f);
                    shape.quadraticTo(23.7f, 12.0f, 18.5f, 17.7f);
                }
                graphics.strokePath(shape, stroke);
                break;
            case Icon::metronome:
                if (!active)
                    graphics.setColour(foreground.withMultipliedAlpha(0.60f));
                shape.startNewSubPath(10.0f, 3.5f);
                shape.lineTo(13.0f, 3.5f);
                shape.lineTo(18.8f, 20.5f);
                shape.lineTo(4.8f, 20.5f);
                shape.closeSubPath();
                shape.startNewSubPath(11.4f, 16.8f);
                shape.lineTo(19.7f, 5.8f);
                graphics.strokePath(shape, stroke);
                graphics.fillEllipse(17.9f, 4.1f, 3.8f, 3.8f);
                break;
        }
    }

private:
    Icon icon;
};

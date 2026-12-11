#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class PerformanceButton final : public juce::TextButton
{
public:
    enum class Icon { record, play, stop, speaker, metronome, save, settings, pan, undo };

    PerformanceButton(Icon glyph, const juce::String& label) : TextButton(label), icon(glyph)
    {
        updateTooltip(label);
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
            updateTooltip(label);
        }
    }

    void setLevel(float value)
    {
        if (level != value)
        {
            level = value;
            repaint();
        }
    }

    std::function<void(float)> onLevelDrag;
    std::function<void()> onContextMenu;

    void mouseDown(const juce::MouseEvent& event) override
    {
        draggingLevel = false;
        contextClick = onContextMenu && event.mods.isPopupMenu();
        if (!contextClick)
            TextButton::mouseDown(event);
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (contextClick)
            return;
        if (isEnabled() && onLevelDrag && (draggingLevel || std::abs(event.getDistanceFromDragStartX()) >= 5))
        {
            draggingLevel = true;
            onLevelDrag(juce::jlimit(0.0f, 1.0f, event.position.x / static_cast<float>(juce::jmax(1, getWidth()))));
            return;
        }
        TextButton::mouseDrag(event);
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        if (contextClick)
        {
            contextClick = false;
            if (isEnabled() && getLocalBounds().contains(event.getPosition()) && onContextMenu)
                onContextMenu();
            return;
        }
        if (draggingLevel)
            setState(buttonNormal);
        draggingLevel = false;
        TextButton::mouseUp(event);
    }

    void mouseDoubleClick(const juce::MouseEvent& event) override
    {
        if (icon == Icon::pan && isEnabled() && onLevelDrag && !event.mods.isPopupMenu())
            onLevelDrag(0.5f);
        else
            TextButton::mouseDoubleClick(event);
    }

    void paintButton(juce::Graphics& graphics, bool highlighted, bool down) override
    {
        const auto enabled = isEnabled();
        const auto active = getToggleState();
        auto& appearance = getLookAndFeel();
        const auto background = findColour(active && icon != Icon::metronome ? buttonOnColourId : buttonColourId);
        appearance.drawButtonBackground(graphics, *this, background, highlighted, down);

        if (onLevelDrag)
        {
            auto fillBounds = getLocalBounds();
            const auto position = juce::roundToInt(getWidth() * level);
            if (icon == Icon::pan)
            {
                const auto centre = fillBounds.getCentreX();
                fillBounds.setLeft(juce::jmin(centre, position));
                fillBounds.setRight(juce::jmax(centre, position));
            }
            else
            {
                fillBounds.setWidth(position);
            }
            if (!fillBounds.isEmpty())
            {
                const juce::Graphics::ScopedSaveState fill(graphics);
                graphics.reduceClipRegion(fillBounds);
                const auto colour = icon == Icon::metronome
                    ? background.interpolatedWith(findColour(buttonOnColourId), active ? 1.0f : 0.45f)
                    : (active ? background.brighter(0.35f) : juce::Colour(0xff345c63));
                appearance.drawButtonBackground(graphics, *this, colour, highlighted, down);
            }
        }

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
            case Icon::pan:
                shape.startNewSubPath(7.5f, 7.5f);
                shape.lineTo(3.0f, 12.0f);
                shape.lineTo(7.5f, 16.5f);
                shape.startNewSubPath(3.0f, 12.0f);
                shape.lineTo(9.0f, 12.0f);
                shape.startNewSubPath(16.5f, 7.5f);
                shape.lineTo(21.0f, 12.0f);
                shape.lineTo(16.5f, 16.5f);
                shape.startNewSubPath(21.0f, 12.0f);
                shape.lineTo(15.0f, 12.0f);
                graphics.strokePath(shape, stroke);
                graphics.fillEllipse(10.7f, 10.7f, 2.6f, 2.6f);
                break;
            case Icon::undo:
                shape.startNewSubPath(8.5f, 4.5f);
                shape.lineTo(3.5f, 9.5f);
                shape.lineTo(8.5f, 14.5f);
                shape.startNewSubPath(3.5f, 9.5f);
                shape.lineTo(14.5f, 9.5f);
                shape.cubicTo(22.0f, 9.5f, 22.0f, 19.5f, 14.5f, 19.5f);
                shape.lineTo(12.0f, 19.5f);
                graphics.strokePath(shape, stroke);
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
            case Icon::save:
                shape.startNewSubPath(4.0f, 3.5f);
                shape.lineTo(16.7f, 3.5f);
                shape.lineTo(20.0f, 6.8f);
                shape.lineTo(20.0f, 20.5f);
                shape.lineTo(4.0f, 20.5f);
                shape.closeSubPath();
                shape.startNewSubPath(8.0f, 3.5f);
                shape.lineTo(8.0f, 9.0f);
                shape.lineTo(15.5f, 9.0f);
                shape.lineTo(15.5f, 3.5f);
                shape.startNewSubPath(7.5f, 20.5f);
                shape.lineTo(7.5f, 13.0f);
                shape.lineTo(16.5f, 13.0f);
                shape.lineTo(16.5f, 20.5f);
                graphics.strokePath(shape, stroke);
                break;
            case Icon::settings:
            {
                const juce::Point<float> centre { 12.0f, 12.0f };
                constexpr int teeth = 8;
                constexpr auto toothAngle = juce::MathConstants<float>::twoPi / teeth;
                shape.startNewSubPath(centre.getPointOnCircumference(7.6f, -0.5f * toothAngle));
                for (int tooth = 0; tooth < teeth; ++tooth)
                {
                    const auto angle = static_cast<float>(tooth) * toothAngle;
                    shape.lineTo(centre.getPointOnCircumference(7.6f, angle - 0.30f * toothAngle));
                    shape.lineTo(centre.getPointOnCircumference(10.3f, angle - 0.22f * toothAngle));
                    shape.lineTo(centre.getPointOnCircumference(10.3f, angle + 0.22f * toothAngle));
                    shape.lineTo(centre.getPointOnCircumference(7.6f, angle + 0.30f * toothAngle));
                }
                shape.closeSubPath();
                shape.addEllipse(8.3f, 8.3f, 7.4f, 7.4f);
                shape.setUsingNonZeroWinding(false);
                graphics.fillPath(shape);
                break;
            }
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
    void updateTooltip(const juce::String& label)
    {
        if (icon == Icon::metronome)
            setTooltip(label + " (drag for volume, right-click for sound)");
        else if (icon == Icon::pan)
            setTooltip(label + " (drag left or right, double-click to centre)");
        else if (icon == Icon::speaker)
            setTooltip(label + " (drag to adjust volume)");
        else
            setTooltip(label);
    }

    Icon icon;
    float level = 0.0f;
    bool draggingLevel = false, contextClick = false;
};

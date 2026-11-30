#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace looper
{
enum class PedalAction { previous, next, record, undo, none };
constexpr auto pedalActionCount = static_cast<std::size_t>(PedalAction::none);

// A MIDI channel message captured from a footswitch. Ignore releases and non-channel messages.
inline std::uint32_t pedalTrigger(const std::uint8_t* bytes, int size) noexcept
{
    if (size < 2 || bytes[1] >= 128)
        return 0;

    const auto type = bytes[0] & 0xf0;
    if (type == 0xc0)
        return (static_cast<std::uint32_t>(bytes[0]) << 16) | (bytes[1] << 8);
    if (size < 3 || bytes[2] == 0 || bytes[2] >= 128 || (type != 0x90 && type != 0xb0))
        return 0;

    const auto value = type == 0xb0 ? bytes[2] : 0;
    return (static_cast<std::uint32_t>(bytes[0]) << 16) | (bytes[1] << 8) | value;
}

class PedalMapping
{
public:
    void assign(PedalAction action, std::uint32_t trigger) noexcept
    {
        if (action == PedalAction::none)
            return;
        if (trigger != 0)
            for (auto& existing : triggers)
                if (existing == trigger)
                    existing = 0;
        triggers[static_cast<std::size_t>(action)] = trigger;
    }

    std::uint32_t get(PedalAction action) const noexcept
    {
        return triggers[static_cast<std::size_t>(action)];
    }

    PedalAction find(std::uint32_t trigger) const noexcept
    {
        if (trigger != 0)
            for (std::size_t index = 0; index < triggers.size(); ++index)
                if (triggers[index] == trigger)
                    return static_cast<PedalAction>(index);
        return PedalAction::none;
    }

    bool reserves(const std::uint8_t* bytes, int size) const noexcept
    {
        if (size < 2)
            return false;
        const auto status = static_cast<std::uint32_t>((bytes[0] & 0xf0) == 0x80 ? bytes[0] + 0x10 : bytes[0]);
        const auto control = (status << 8) | bytes[1];
        for (const auto trigger : triggers)
            if (trigger != 0 && (trigger >> 8) == control)
                return true;
        return false;
    }

private:
    std::array<std::uint32_t, pedalActionCount> triggers {};
};
}

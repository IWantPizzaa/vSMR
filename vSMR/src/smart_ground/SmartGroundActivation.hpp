#pragma once

#include <atomic>
#include <string>

namespace VsmrSmartGround
{
    enum class ActivationCommand { Unrecognized, Toggle, Enable, Disable, Status };

    // The caller supplies the trimmed, case-normalized EuroScope command.
    inline ActivationCommand ParseActivationCommand(const std::string& command)
    {
        for (const char* prefix : { ".smr sg", ".smr smart ground" })
        {
            if (command == prefix) return ActivationCommand::Toggle;
            if (command == std::string(prefix) + " on") return ActivationCommand::Enable;
            if (command == std::string(prefix) + " off") return ActivationCommand::Disable;
            if (command == std::string(prefix) + " status") return ActivationCommand::Status;
        }
        return ActivationCommand::Unrecognized;
    }

    enum class ConditionCommand { None, SingleAxis, DualAxis, FreeSW, OccupiedSW, Usage };
    inline ConditionCommand ParseConditionCommand(const std::string& command)
    {
        for (const char* prefix : { ".smr sg ", ".smr smart ground " }) {
            if (command.rfind(prefix, 0) != 0) continue;
            const auto arg = command.substr(std::char_traits<char>::length(prefix));
            if (arg == "axes single") return ConditionCommand::SingleAxis;
            if (arg == "axes dual") return ConditionCommand::DualAxis;
            if (arg == "sw free") return ConditionCommand::FreeSW;
            if (arg == "sw occupied") return ConditionCommand::OccupiedSW;
            if (arg == "axes" || arg == "sw" || arg.rfind("axes ", 0) == 0 || arg.rfind("sw ", 0) == 0)
                return ConditionCommand::Usage;
        }
        return ConditionCommand::None;
    }

    struct OperatingConditions
    {
        bool dual = false, occupied = false;
        bool Apply(ConditionCommand command)
        {
            const auto before = *this;
            if (command == ConditionCommand::SingleAxis) dual = false;
            if (command == ConditionCommand::DualAxis) dual = true;
            if (command == ConditionCommand::FreeSW) occupied = false;
            if (command == ConditionCommand::OccupiedSW) occupied = true;
            return dual != before.dual || occupied != before.occupied;
        }
        std::string Summary() const
        {
            return std::string("LFPG axes: ") + (dual ? "dual" : "single") +
                " | SW1-SW4: " + (occupied ? "occupied" : "free");
        }
    };

    // Session-only: never restore this switch from settings or an ASR file.
    class Activation
    {
    public:
        bool IsEnabled() const noexcept { return enabled_.load(std::memory_order_acquire); }
        bool SetEnabled(bool enabled) noexcept { return enabled_.exchange(enabled, std::memory_order_acq_rel) != enabled; }
    private:
        std::atomic<bool> enabled_{ false };
    };
}

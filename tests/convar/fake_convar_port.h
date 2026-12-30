#pragma once

// In-memory fake ConVarPort for host-side contract tests.
//
// The fake follows the same fail-closed rules as the SourceMod binding:
// validation happens before capability/lookup checks, capability=false (or an
// unverified status) returns Permission, write/watch from inside a change
// callback returns Conflict, UnwatchIfCurrent() refuses while dispatching, and
// callback exceptions are caught and counted. It has no SDK dependency.

#include "template_ext/convar_port.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace convar_test
{

using template_ext::ConVarBool;
using template_ext::ConVarFloat;
using template_ext::ConVarInt;
using template_ext::ConVarString;
using template_ext::ErrorKind;
using template_ext::Fail;
using template_ext::Result;

class FakeConVarPort final : public template_ext::ConVarPort
{
public:
    using ConVarCapabilities = template_ext::ConVarCapabilities;
    using ConVarStatus = template_ext::ConVarStatus;
    using ConVarType = template_ext::ConVarType;
    using ConVarValue = template_ext::ConVarValue;

    struct FakeVar
    {
        bool bool_value = false;
        std::int32_t int_value = 0;
        float float_value = 0.0f;
        std::string string_value;
        bool exposes_string = true;
    };

    struct EmitResult
    {
        int delivered = 0;
        int exceptions = 0;
    };

    FakeConVarPort()
    {
        capabilities_.find = true;
        capabilities_.read = true;
        capabilities_.write = true;
        capabilities_.watch = true;
        capabilities_.create = false;
        status_.verified = true;
        status_.detail = "fake convar port ready";
    }

    void SetCapabilities(ConVarCapabilities capabilities) noexcept
    {
        capabilities_ = capabilities;
    }

    void SetVerified(bool verified) noexcept
    {
        status_.verified = verified;
        status_.detail =
            verified ? "fake convar port ready" : "fake convar port unavailable";
    }

    [[nodiscard]] ConVarStatus Status() const override { return status_; }
    [[nodiscard]] ConVarCapabilities Capabilities() const override
    {
        return capabilities_;
    }

    bool AddVar(std::string name, FakeVar var)
    {
        if (!template_ext::ValidConVarName(name))
            return false;
        if (FindVar(name) != nullptr)
            return false;
        vars_.push_back(Entry{std::move(name), std::move(var)});
        return true;
    }

    bool RemoveVar(std::string_view name)
    {
        for (auto it = vars_.begin(); it != vars_.end(); ++it)
        {
            if (it->name == name)
            {
                vars_.erase(it);
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::size_t WatchCount() const noexcept
    {
        return watches_.size();
    }

    [[nodiscard]] std::size_t VarCount() const noexcept
    {
        return vars_.size();
    }

    [[nodiscard]] Result<bool> Find(std::string_view name) const override
    {
        const auto name_check = template_ext::ValidateConVarName(name);
        if (!name_check)
            return Fail(name_check.error());
        if (!Available(capabilities_.find))
            return Fail(ErrorKind::Permission, "convar find capability unavailable");
        return FindVar(name) != nullptr;
    }

    [[nodiscard]] Result<ConVarValue> Read(std::string_view name,
                                           ConVarType type) const override
    {
        const auto name_check = template_ext::ValidateConVarName(name);
        if (!name_check)
            return Fail(name_check.error());
        const auto type_check = template_ext::ValidateConVarType(type);
        if (!type_check)
            return Fail(type_check.error());
        if (!Available(capabilities_.read))
            return Fail(ErrorKind::Permission, "convar read capability unavailable");
        const Entry *entry = FindVar(name);
        if (entry == nullptr)
            return Fail(ErrorKind::NotFound, "convar not found");
        if (type == ConVarType::String && !entry->var.exposes_string)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "convar has no string representation");
        }
        return ReadView(entry->var, type);
    }

    [[nodiscard]] Result<void> Write(std::string_view name,
                                     const ConVarValue &value) override
    {
        const auto name_check = template_ext::ValidateConVarName(name);
        if (!name_check)
            return Fail(name_check.error());
        const auto value_check = template_ext::ValidateConVarValue(value);
        if (!value_check)
            return Fail(value_check.error());
        if (!Available(capabilities_.write))
            return Fail(ErrorKind::Permission, "convar write capability unavailable");
        if (dispatch_depth_ > 0)
        {
            return Fail(ErrorKind::Conflict,
                        "convar write is not allowed from inside a change callback");
        }
        Entry *entry = FindVar(name);
        if (entry == nullptr)
            return Fail(ErrorKind::NotFound, "convar not found");
        if (std::holds_alternative<std::string>(value) &&
            !entry->var.exposes_string)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "convar has no string representation");
        }
        StoreValue(entry->var, value);
        return {};
    }

    [[nodiscard]] Result<template_ext::ConVarLease> Watch(
        std::string_view name, ConVarType type,
        template_ext::ConVarChangeCallback callback) override
    {
        const auto name_check = template_ext::ValidateConVarName(name);
        if (!name_check)
            return Fail(name_check.error());
        const auto type_check = template_ext::ValidateConVarType(type);
        if (!type_check)
            return Fail(type_check.error());
        if (!callback)
            return Fail(ErrorKind::InvalidArgument, "convar change callback is empty");
        if (!Available(capabilities_.watch))
            return Fail(ErrorKind::Permission, "convar watch capability unavailable");
        if (dispatch_depth_ > 0)
        {
            return Fail(ErrorKind::Conflict,
                        "convar watch cannot be changed from inside a change callback");
        }
        const Entry *entry = FindVar(name);
        if (entry == nullptr)
            return Fail(ErrorKind::NotFound, "convar not found");
        if (type == ConVarType::String && !entry->var.exposes_string)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "convar has no string representation");
        }
        try
        {
            const std::uint64_t id = NextWatchId();
            watches_.push_back(
                WatchEntry{id, std::string(name), type, std::move(callback)});
            try
            {
                return MakeWatchLease(id, std::string(name), type, capabilities_);
            }
            catch (...)
            {
                if (!watches_.empty() && watches_.back().id == id)
                    watches_.pop_back();
                throw;
            }
        }
        catch (...)
        {
            return Fail(ErrorKind::Internal, "fake convar watch registration failed");
        }
    }

    void UnwatchAll() noexcept override
    {
        if (dispatch_depth_ > 0)
            return;
        watches_.clear();
    }

    // Test driver: delivers a change for `name` to every matching watch and
    // returns how many callbacks ran / threw. The fake swallows callback
    // exceptions like the real binding so they never escape into "the engine".
    EmitResult EmitChange(std::string_view name,
                          std::optional<std::string> old_string = std::nullopt)
    {
        EmitResult result;
        const std::size_t count = watches_.size();
        ++dispatch_depth_;
        struct DepthGuard
        {
            int &depth;
            ~DepthGuard() { --depth; }
        } guard{dispatch_depth_};
        for (std::size_t index = 0; index < count; ++index)
        {
            if (index >= watches_.size())
                break;
            const WatchEntry &watch = watches_[index];
            if (watch.name != name)
                continue;
            const Entry *entry = FindVar(name);
            if (entry == nullptr)
                continue;
            template_ext::ConVarChange change;
            change.name = std::string(name);
            change.type = watch.type;
            change.new_value = ReadView(entry->var, watch.type);
            change.old_string = old_string.has_value() ? *old_string : std::string();
            change.has_old_string = old_string.has_value();
            ++result.delivered;
            try
            {
                watch.callback(change);
            }
            catch (...)
            {
                ++result.exceptions;
            }
        }
        return result;
    }

protected:
    [[nodiscard]] bool UnwatchIfCurrent(std::uint64_t watch_id) noexcept override
    {
        if (dispatch_depth_ > 0)
            return false;
        for (auto it = watches_.begin(); it != watches_.end(); ++it)
        {
            if (it->id == watch_id)
            {
                watches_.erase(it);
                return true;
            }
        }
        // Stale lease: already gone; never touches a newer watch.
        return true;
    }

private:
    struct Entry
    {
        std::string name;
        FakeVar var;
    };

    struct WatchEntry
    {
        std::uint64_t id = 0;
        std::string name;
        ConVarType type = ConVarType::Bool;
        template_ext::ConVarChangeCallback callback;
    };

    [[nodiscard]] bool Available(bool capability) const noexcept
    {
        return status_.verified && capability;
    }

    [[nodiscard]] Entry *FindVar(std::string_view name)
    {
        for (Entry &entry : vars_)
        {
            if (entry.name == name)
                return &entry;
        }
        return nullptr;
    }

    [[nodiscard]] const Entry *FindVar(std::string_view name) const
    {
        for (const Entry &entry : vars_)
        {
            if (entry.name == name)
                return &entry;
        }
        return nullptr;
    }

    [[nodiscard]] static ConVarValue ReadView(const FakeVar &var,
                                              ConVarType type)
    {
        switch (type)
        {
        case ConVarType::Bool:
            return ConVarBool(var.bool_value);
        case ConVarType::Int:
            return ConVarInt(var.int_value);
        case ConVarType::Float:
            return ConVarFloat(var.float_value);
        case ConVarType::String:
            return ConVarString(var.string_value);
        }
        return ConVarBool(false);
    }

    static void StoreValue(FakeVar &var, const ConVarValue &value)
    {
        if (const auto *flag = std::get_if<bool>(&value))
        {
            var.bool_value = *flag;
            var.int_value = *flag ? 1 : 0;
            var.float_value = *flag ? 1.0F : 0.0F;
            var.string_value = *flag ? "1" : "0";
            return;
        }
        if (const auto *integer = std::get_if<std::int32_t>(&value))
        {
            var.int_value = *integer;
            var.bool_value = *integer != 0;
            var.float_value = static_cast<float>(*integer);
            var.string_value = std::to_string(*integer);
            return;
        }
        if (const auto *number = std::get_if<float>(&value))
        {
            var.float_value = *number;
            var.int_value = static_cast<std::int32_t>(*number);
            var.bool_value = *number != 0.0F;
            var.string_value = std::to_string(*number);
            return;
        }
        if (const auto *text = std::get_if<std::string>(&value))
        {
            var.string_value = *text;
        }
    }

    [[nodiscard]] std::uint64_t NextWatchId() noexcept
    {
        if (last_watch_id_ == std::numeric_limits<std::uint64_t>::max())
            last_watch_id_ = 0;
        ++last_watch_id_;
        return last_watch_id_;
    }

    ConVarCapabilities capabilities_;
    ConVarStatus status_;
    std::vector<Entry> vars_;
    std::vector<WatchEntry> watches_;
    std::uint64_t last_watch_id_ = 0;
    int dispatch_depth_ = 0;
};

} // namespace convar_test

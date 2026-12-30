#pragma once

// Minimal fake classic Source 1 ICvar/ConVar (engine ABI) surface for host
// tests of SourceModConVarBinding's lazy-attach state machine.
//
// It mirrors only the declarations sourcemod_convar_binding.cpp uses under
// the classic Source 1 ICvar/ConVar ABI. The real headers are still
// compile-checked separately against the engine SDKs; this fake lets the host
// test drive g_pCVar null -> live -> null transitions, listener install
// failures and multiple binding instances without an engine.

#include <cstdlib>
#include <string>
#include <utility>

#define CVAR_INTERFACE_VERSION "VEngineCvar007"
#define FCVAR_NEVER_AS_STRING (1 << 12)

class IConVar
{
public:
    virtual ~IConVar() = default;
    virtual const char *GetName() const = 0;
    virtual bool IsFlagSet(int flag) const = 0;
};

using FnChangeCallback_t = void (*)(IConVar *var, const char *old_value,
                                    float old_float);

class ConVar final : public IConVar
{
public:
    ConVar(std::string name, std::string value, int flags = 0)
        : name_(std::move(name)), string_value_(std::move(value)),
          flags_(flags)
    {
        float_value_ =
            static_cast<float>(std::atof(string_value_.c_str()));
        int_value_ = static_cast<int>(float_value_);
    }

    [[nodiscard]] const char *GetName() const override
    {
        return name_.c_str();
    }

    [[nodiscard]] bool IsFlagSet(int flag) const override
    {
        return (flags_ & flag) != 0;
    }

    [[nodiscard]] bool GetBool() const { return int_value_ != 0; }
    [[nodiscard]] int GetInt() const { return int_value_; }
    [[nodiscard]] float GetFloat() const { return float_value_; }

    [[nodiscard]] const char *GetString() const
    {
        if ((flags_ & FCVAR_NEVER_AS_STRING) != 0)
            return "FCVAR_NEVER_AS_STRING";
        return string_value_.c_str();
    }

    void SetValue(int value)
    {
        int_value_ = value;
        float_value_ = static_cast<float>(value);
        string_value_ = std::to_string(value);
    }

    void SetValue(float value)
    {
        float_value_ = value;
        int_value_ = static_cast<int>(value);
        string_value_ = std::to_string(value);
    }

    void SetValue(const char *value)
    {
        string_value_ = value != nullptr ? value : "";
        float_value_ = static_cast<float>(std::atof(string_value_.c_str()));
        int_value_ = static_cast<int>(float_value_);
    }

private:
    std::string name_;
    std::string string_value_;
    int flags_ = 0;
    float float_value_ = 0.0F;
    int int_value_ = 0;
};

class ICvar
{
public:
    virtual ~ICvar() = default;
    virtual ConVar *FindVar(const char *var_name) = 0;
    virtual void InstallGlobalChangeCallback(FnChangeCallback_t callback) = 0;
    virtual void RemoveGlobalChangeCallback(FnChangeCallback_t callback) = 0;
};

extern ICvar *g_pCVar;

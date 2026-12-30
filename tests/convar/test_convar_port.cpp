// SDK-free ConVar port tests: value/name validation, typed views, error paths
// and capability fail-closed behaviour through the in-memory fake port.

#include "convar_test_support.h"
#include "fake_convar_port.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

using template_ext::ConVarBool;
using template_ext::ConVarCapabilities;
using template_ext::ConVarChangeCallback;
using template_ext::ConVarFloat;
using template_ext::ConVarInt;
using template_ext::ConVarString;
using template_ext::ConVarType;
using template_ext::ConVarTypeOf;
using template_ext::ConVarValue;
using template_ext::ErrorKind;

namespace
{

CONVAR_TEST(ValueFactoriesAndTypes)
{
    const ConVarValue flag = ConVarBool(true);
    const ConVarValue integer = ConVarInt(-7);
    const ConVarValue number = ConVarFloat(1.5F);
    const ConVarValue text = ConVarString("hello");
    const ConVarValue literal = ConVarString(std::string_view("literal"));
    const ConVarValue owned = ConVarString(std::string("owned"));

    CHECK(std::holds_alternative<bool>(flag));
    CHECK(std::holds_alternative<std::int32_t>(integer));
    CHECK(std::holds_alternative<float>(number));
    CHECK(std::holds_alternative<std::string>(text));
    CHECK(std::holds_alternative<std::string>(literal));
    CHECK(std::holds_alternative<std::string>(owned));

    CHECK_EQ(ConVarTypeOf(flag), ConVarType::Bool);
    CHECK_EQ(ConVarTypeOf(integer), ConVarType::Int);
    CHECK_EQ(ConVarTypeOf(number), ConVarType::Float);
    CHECK_EQ(ConVarTypeOf(text), ConVarType::String);

    CHECK(std::get<bool>(flag));
    CHECK_EQ(std::get<std::int32_t>(integer), std::int32_t{-7});
    CHECK_EQ(std::get<float>(number), 1.5F);
    CHECK_EQ(std::get<std::string>(text), std::string("hello"));
    CHECK_EQ(std::get<std::string>(literal), std::string("literal"));
    CHECK_EQ(std::get<std::string>(owned), std::string("owned"));

    // Naming a constructor explicitly avoids the variant<bool, string> trap:
    // a bare string literal would have chosen the bool alternative.
    ConVarValue default_value;
    default_value = ConVarBool(true);
    CHECK(std::holds_alternative<bool>(default_value));
    CHECK(!default_value.valueless_by_exception());

    CHECK_OK(template_ext::ValidateConVarValue(flag));
    CHECK_OK(template_ext::ValidateConVarValue(integer));
    CHECK_OK(template_ext::ValidateConVarValue(number));
    CHECK_OK(template_ext::ValidateConVarValue(text));

    CHECK_OK(template_ext::ValidateConVarType(ConVarType::Bool));
    CHECK_OK(template_ext::ValidateConVarType(ConVarType::Int));
    CHECK_OK(template_ext::ValidateConVarType(ConVarType::Float));
    CHECK_OK(template_ext::ValidateConVarType(ConVarType::String));
    CHECK_ERR(template_ext::ValidateConVarType(static_cast<ConVarType>(99)),
              ErrorKind::InvalidArgument);
}

CONVAR_TEST(NameValidation)
{
    CHECK(template_ext::ValidConVarName("sv_cheats"));
    CHECK(template_ext::ValidConVarName("mp_timelimit"));
    CHECK(template_ext::ValidConVarName("sm_version"));
    CHECK(template_ext::ValidConVarName("a.b-c_9"));
    CHECK(template_ext::ValidConVarName(std::string(128, 'a')));

    CHECK(!template_ext::ValidConVarName(""));
    CHECK(!template_ext::ValidConVarName(std::string(129, 'a')));
    CHECK(!template_ext::ValidConVarName("sv cheats"));
    CHECK(!template_ext::ValidConVarName("sv_cheats\n"));
    CHECK(!template_ext::ValidConVarName("sv_cheats;quit"));
    CHECK(!template_ext::ValidConVarName("sv_cheats\""));
    CHECK(!template_ext::ValidConVarName("sv_cheats\'"));
    CHECK(!template_ext::ValidConVarName("sv_cheats%n"));
    CHECK(!template_ext::ValidConVarName(std::string("sv_cheats\0x", 11)));
    CHECK(!template_ext::ValidConVarName("+sv_cheats"));

    CHECK_OK(template_ext::ValidateConVarName("sv_cheats"));
    CHECK_ERR(template_ext::ValidateConVarName("bad name"),
              ErrorKind::InvalidArgument);
    CHECK_ERR(template_ext::ValidateConVarName(""), ErrorKind::InvalidArgument);
}

CONVAR_TEST(StringAndFloatValidation)
{
    CHECK(template_ext::ValidConVarStringValue(""));
    CHECK(template_ext::ValidConVarStringValue("hello world"));
    CHECK(template_ext::ValidConVarStringValue("line %s %n text"));
    CHECK(template_ext::ValidConVarStringValue("utf8: \xE4\xBD\xA0\xE5\xA5\xBD"));
    CHECK(template_ext::ValidConVarStringValue(std::string(4096, 'x')));

    CHECK(!template_ext::ValidConVarStringValue(std::string(4097, 'x')));
    CHECK(!template_ext::ValidConVarStringValue("line\nbreak"));
    CHECK(!template_ext::ValidConVarStringValue("line\rbreak"));
    CHECK(!template_ext::ValidConVarStringValue("tab\there"));
    CHECK(!template_ext::ValidConVarStringValue(std::string("nul\0inside", 9)));
    CHECK(!template_ext::ValidConVarStringValue(std::string(1, '\x7F')));
    CHECK(!template_ext::ValidConVarStringValue(std::string(1, '\x1B')));

    CHECK(template_ext::ValidConVarFloat(0.0F));
    CHECK(template_ext::ValidConVarFloat(-1.25F));
    CHECK(template_ext::ValidConVarFloat(std::numeric_limits<float>::max()));
    CHECK(!template_ext::ValidConVarFloat(
        std::numeric_limits<float>::quiet_NaN()));
    CHECK(!template_ext::ValidConVarFloat(
        std::numeric_limits<float>::infinity()));
    CHECK(!template_ext::ValidConVarFloat(
        -std::numeric_limits<float>::infinity()));

    CHECK_ERR(template_ext::ValidateConVarValue(ConVarString("bad\nvalue")),
              ErrorKind::InvalidArgument);
    CHECK_ERR(template_ext::ValidateConVarValue(
                  ConVarFloat(std::numeric_limits<float>::quiet_NaN())),
              ErrorKind::InvalidArgument);
    CHECK_ERR(template_ext::ValidateConVarValue(
                  ConVarFloat(std::numeric_limits<float>::infinity())),
              ErrorKind::InvalidArgument);
    CHECK_OK(template_ext::ValidateConVarValue(ConVarFloat(-2.5F)));
}

CONVAR_TEST(FakeFindReadWrite)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_target", {.bool_value = true,
                                    .int_value = 42,
                                    .float_value = 42.0F,
                                    .string_value = "42"}));
    CHECK(!port.AddVar("sv_target", {}));
    CHECK(!port.AddVar("bad name", {}));
    CHECK_EQ(port.VarCount(), std::size_t{1});

    CHECK_OK(port.Find("sv_target"));
    CHECK(*port.Find("sv_target"));
    CHECK_OK(port.Find("sv_missing"));
    CHECK(!*port.Find("sv_missing"));

    const auto as_int = port.Read("sv_target", ConVarType::Int);
    CHECK_OK(as_int);
    CHECK_EQ(std::get<std::int32_t>(*as_int), std::int32_t{42});

    const auto as_float = port.Read("sv_target", ConVarType::Float);
    CHECK_OK(as_float);
    CHECK_EQ(std::get<float>(*as_float), 42.0F);

    const auto as_bool = port.Read("sv_target", ConVarType::Bool);
    CHECK_OK(as_bool);
    CHECK(std::get<bool>(*as_bool));

    const auto as_string = port.Read("sv_target", ConVarType::String);
    CHECK_OK(as_string);
    CHECK_EQ(std::get<std::string>(*as_string), std::string("42"));

    CHECK_OK(port.Write("sv_target", ConVarInt(7)));
    CHECK_EQ(std::get<std::int32_t>(
                 *port.Read("sv_target", ConVarType::Int)),
             std::int32_t{7});
    CHECK_EQ(std::get<std::string>(
                 *port.Read("sv_target", ConVarType::String)),
             std::string("7"));

    CHECK_OK(port.Write("sv_target", ConVarBool(false)));
    CHECK(!std::get<bool>(*port.Read("sv_target", ConVarType::Bool)));

    CHECK_OK(port.Write("sv_target", ConVarFloat(2.5F)));
    CHECK_EQ(std::get<float>(*port.Read("sv_target", ConVarType::Float)), 2.5F);

    CHECK_OK(port.Write("sv_target", ConVarString("text")));
    CHECK_EQ(std::get<std::string>(
                 *port.Read("sv_target", ConVarType::String)),
             std::string("text"));

    // Error paths: validation first, then lookup.
    CHECK_ERR(port.Find("bad name"), ErrorKind::InvalidArgument);
    CHECK_ERR(port.Read("sv_target", static_cast<ConVarType>(42)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Read("bad name", ConVarType::Int),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Read("sv_missing", ConVarType::Int), ErrorKind::NotFound);
    CHECK_ERR(port.Write("sv_missing", ConVarInt(1)), ErrorKind::NotFound);
    CHECK_ERR(port.Write("sv_target",
                         ConVarFloat(std::numeric_limits<float>::quiet_NaN())),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Write("sv_target", ConVarString("bad\nvalue")),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Write("bad name", ConVarInt(1)),
              ErrorKind::InvalidArgument);

    // A convar without a string representation fails closed on string access.
    convar_test::FakeConVarPort::FakeVar flag_only;
    flag_only.exposes_string = false;
    flag_only.bool_value = true;
    CHECK(port.AddVar("sv_flag_only", flag_only));
    const auto flag_read = port.Read("sv_flag_only", ConVarType::Bool);
    CHECK_OK(flag_read);
    CHECK(std::get<bool>(*flag_read));
    CHECK_ERR(port.Read("sv_flag_only", ConVarType::String),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Write("sv_flag_only", ConVarString("text")),
              ErrorKind::InvalidArgument);
    CHECK_OK(port.Write("sv_flag_only", ConVarBool(false)));
    CHECK(!std::get<bool>(*port.Read("sv_flag_only", ConVarType::Bool)));
}

CONVAR_TEST(FakeCapabilitiesFailClosed)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_target", {.string_value = "1"}));

    const auto caps = port.Capabilities();
    CHECK(caps.find);
    CHECK(caps.read);
    CHECK(caps.write);
    CHECK(caps.watch);
    CHECK(!caps.create);
    CHECK(port.Status().verified);

    ConVarCapabilities no_find = caps;
    no_find.find = false;
    port.SetCapabilities(no_find);
    CHECK_ERR(port.Find("sv_target"), ErrorKind::Permission);
    CHECK_OK(port.Read("sv_target", ConVarType::String));
    port.SetCapabilities(caps);

    ConVarCapabilities only_read = {};
    only_read.read = true;
    port.SetCapabilities(only_read);
    const auto read = port.Read("sv_target", ConVarType::String);
    CHECK_OK(read);
    CHECK_ERR(port.Find("sv_target"), ErrorKind::Permission);
    CHECK_ERR(port.Write("sv_target", ConVarInt(1)), ErrorKind::Permission);
    CHECK_ERR(
        port.Watch("sv_target", ConVarType::String,
                   [](const template_ext::ConVarChange &) {}),
        ErrorKind::Permission);
    CHECK_EQ(port.WatchCount(), std::size_t{0});

    port.SetCapabilities(caps);
    port.SetVerified(false);
    CHECK_ERR(port.Find("sv_target"), ErrorKind::Permission);
    CHECK_ERR(port.Read("sv_target", ConVarType::Int), ErrorKind::Permission);
    CHECK_ERR(port.Write("sv_target", ConVarInt(1)), ErrorKind::Permission);
    CHECK_ERR(port.Watch("sv_target", ConVarType::Int,
                         [](const template_ext::ConVarChange &) {}),
              ErrorKind::Permission);
    CHECK_EQ(port.WatchCount(), std::size_t{0});

    port.SetVerified(true);
    CHECK_OK(port.Read("sv_target", ConVarType::String));
}

CONVAR_TEST(FakeWriteValidationOrder)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_target", {.string_value = "1"}));

    // Invalid arguments are rejected before any capability or lookup error.
    port.SetVerified(false);
    CHECK_ERR(port.Write("bad name", ConVarInt(1)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Write("sv_missing",
                         ConVarFloat(std::numeric_limits<float>::quiet_NaN())),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Write("sv_missing", ConVarInt(1)),
              ErrorKind::Permission);
    port.SetVerified(true);
    CHECK_ERR(port.Write("sv_missing", ConVarInt(1)), ErrorKind::NotFound);
    CHECK_ERR(port.Read("sv_missing", ConVarType::Int), ErrorKind::NotFound);

    // A failed write must not mutate the stored value.
    CHECK_ERR(port.Write("sv_target",
                         ConVarFloat(std::numeric_limits<float>::infinity())),
              ErrorKind::InvalidArgument);
    CHECK_EQ(std::get<std::string>(
                 *port.Read("sv_target", ConVarType::String)),
             std::string("1"));
}

} // namespace

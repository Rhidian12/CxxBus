// MIT License
//
// Copyright (c) 2026 Rhidian De Wit
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace cxxbus
{
  class Signature;
  class SignatureView;
  class ObjectPath;
  class ObjectPathView;
  class DBusInterfaceName;
  class DBusInterfaceNameView;
  class Variant;
  class FastVariant;
  class UnixFD;
  template <typename... Ts>
  class MultipleCompleteTypes;

  namespace detail
  {
    template <typename T, template <typename...> typename Template>
    constexpr bool IS_SPECIALISATION = false;

    template <template <typename...> typename Template, typename... Args>
    constexpr bool IS_SPECIALISATION<Template<Args...>, Template> = true;

    template <typename T>
    struct IsArray : public std::false_type
    {
    };

    template <typename T, size_t N>
    struct IsArray<std::array<T, N>> : public std::true_type
    {
    };
  }  // namespace detail

  template <typename T, template <typename...> typename Template>
  concept IsSpecialisation = detail::IS_SPECIALISATION<std::remove_cvref_t<T>, Template>;

  template <typename T>
  concept IsDBusUnixFD = std::same_as<T, UnixFD>;

  template <typename T>
  inline constexpr bool IsDBusBasicFixedType_v =
      std::disjunction_v<std::is_same<T, uint8_t>, std::is_same<T, bool>, std::is_same<T, int16_t>,
                         std::is_same<T, uint16_t>, std::is_same<T, int32_t>, std::is_same<T, uint32_t>,
                         std::is_same<T, int64_t>, std::is_same<T, uint64_t>, std::is_same<T, float>,
                         std::is_same<T, double>>;

  template <typename T>
  concept IsDBusBasicFixedType = IsDBusBasicFixedType_v<std::decay_t<T>> || IsDBusUnixFD<std::decay_t<T>>;

  template <typename T>
  inline constexpr bool IsStringType_v =
      std::disjunction_v<std::is_same<T, char const*>, std::is_same<T, char*>, std::is_same<T, char[]>,
                         std::is_same<T, std::string>, std::is_same<T, std::string_view>>;

  template <typename T>
  concept IsRawStringLiteral = std::same_as<std::decay_t<T>, char const*> || std::same_as<std::decay_t<T>, char*> ||
                               std::same_as<std::decay_t<T>, char[]>;

  template <typename T>
  concept IsString = IsStringType_v<std::decay_t<T>>;

  template <typename T>
  concept IsDBusBasicStringlikeType =
      IsString<std::decay_t<T>> || std::same_as<std::decay_t<T>, ObjectPath> ||
      std::same_as<std::decay_t<T>, Signature> || std::same_as<std::decay_t<T>, DBusInterfaceName> ||
      std::same_as<std::decay_t<T>, SignatureView> || std::same_as<std::decay_t<T>, ObjectPathView> ||
      std::same_as<std::decay_t<T>, DBusInterfaceNameView>;

  template <typename T>
  concept IsViewlikeType =
      std::same_as<std::decay_t<T>, SignatureView> || std::same_as<std::decay_t<T>, ObjectPathView> ||
      std::same_as<std::decay_t<T>, DBusInterfaceNameView> || std::same_as<std::decay_t<T>, std::string_view>;

  template <typename T>
  concept IsDBusMultipleCompleteTypes = IsSpecialisation<T, MultipleCompleteTypes>;

  template <typename T>
  concept IsDBusBasicType = IsDBusBasicFixedType<std::decay_t<T>> || IsDBusBasicStringlikeType<std::decay_t<T>> ||
                            IsDBusMultipleCompleteTypes<std::decay_t<T>>;

  template <typename T>
  concept IsDBusArray = IsSpecialisation<T, std::vector> || detail::IsArray<T>::value;

  template <typename T>
  concept IsDBusStruct = IsSpecialisation<T, std::tuple>;

  template <typename T>
  concept IsDBusVariant = std::is_same_v<T, Variant> || std::is_same_v<T, FastVariant>;

  template <typename T>
  concept IsDBusFastVariant = std::is_same_v<T, FastVariant>;

  template <typename T>
  concept IsDBusMap = IsSpecialisation<T, std::map>;

  template <typename T>
  concept IsDBusContainer = IsDBusArray<std::decay_t<T>> || IsDBusMap<std::decay_t<T>> ||
                            IsDBusStruct<std::decay_t<T>> || IsDBusVariant<std::decay_t<T>>;

  template <typename T>
  concept IsDBusType = IsDBusBasicType<std::decay_t<T>> || IsDBusContainer<std::decay_t<T>>;
}  // namespace cxxbus

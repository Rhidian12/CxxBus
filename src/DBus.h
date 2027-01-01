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

#include <sys/types.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "ConstexprTypeName.h"
#include "DBusConcepts.h"
#include "DBusHelpers.h"
#include "DBusTypes.h"
#include "Log.h"

namespace cxxbus
{
  inline void ApplyPadding(std::vector<byte>& bytes, uint8_t alignment)
  {
    size_t const result{bytes.size() % alignment};
    if (result != 0)
    {
      bytes.resize(bytes.size() + (alignment - result));
    }
  }

  inline uint32_t AddPaddingToSize(uint32_t& size, uint8_t alignment)
  {
    uint32_t const result{size % alignment};
    if (result == 0) return 0;

    size += alignment - result;

    return alignment - result;
  }

  inline void SkipPadding(uint32_t& arrPointer, uint8_t alignment)
  {
    uint32_t const result{arrPointer % alignment};
    if (result == 0) return;

    arrPointer += alignment - result;
  }

  template <IsDBusType T>
  void MarshalDBusTypeImpl(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs);

  template <IsDBusType T>
  T UnmarshalDBusTypeImpl(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs);

  struct InPlaceT
  {
  };
  constexpr InPlaceT in_place{};

  struct DeserializedVariantTag
  {
  };
  constexpr DeserializedVariantTag deserialized_variant_tag{};

  class VariantUnmarshalError : public std::runtime_error
  {
   public:
    using std::runtime_error::runtime_error;
  };

  struct VariantVTable
  {
    void (*marshalDataFunc)(void const*, std::vector<byte>&, std::vector<UnixFD>&);
  };

  template <typename T, typename TOVerride = std::remove_cvref_t<T>>
  inline static constexpr VariantVTable vTableInstance{
      .marshalDataFunc = [](void const* data, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
      {
        if constexpr (std::is_pointer_v<std::remove_cvref_t<T>>)
        {
          TOVerride castData{static_cast<std::remove_reference_t<T>>(data)};
          MarshalDBusTypeImpl(castData, dbusType, unixFDs);
        }
        else if constexpr (IsViewlikeType<TOVerride>)
        {
          decltype(GetViewlikeTypeOf<T>()) castData{static_cast<std::remove_reference_t<T>>(data)};
          MarshalDBusTypeImpl(castData, dbusType, unixFDs);
        }
        else
        {
          TOVerride const* castData{static_cast<std::remove_reference_t<T> const*>(data)};
          MarshalDBusTypeImpl(*castData, dbusType, unixFDs);
        }
      }};

  class Variant
  {
   public:
    inline constexpr static uint32_t SMALL_BUFFER_SIZE = 32;

   private:
    struct VariantData
    {
      Signature signature;
      uint8_t dataAlignment;
      std::variant<std::shared_ptr<void>, std::array<byte, SMALL_BUFFER_SIZE>> data;
      VariantVTable const* vTable;

      bool operator==(VariantData const& other) const noexcept
      {
        return signature == other.signature && dataAlignment == other.dataAlignment && data == other.data;
      }
    };

    struct DeserializedVariantData
    {
      Signature signature;
      std::variant<std::shared_ptr<std::vector<byte>>, std::array<byte, SMALL_BUFFER_SIZE>> data;
      std::vector<UnixFD> unixFDs;

      bool operator==(DeserializedVariantData const&) const noexcept = default;
    };

    std::variant<VariantData, DeserializedVariantData, std::monostate> m_variantData;

   public:
    Variant()
      : m_variantData{std::monostate{}}
    {
    }

    template <IsDBusType T>
    static Variant Create(T&& value)
    {
      Variant variant;
      if constexpr (std::is_trivially_copyable_v<std::remove_cvref_t<T>>)
      {
        if (sizeof(std::remove_cvref_t<T>) <= SMALL_BUFFER_SIZE)
        {
          std::array<byte, SMALL_BUFFER_SIZE> buff{};
          std::memcpy(buff.data(), &value, sizeof(std::remove_cvref_t<T>));
          variant.m_variantData.emplace<VariantData>(Signature{std::string{GetTypeSignature<std::remove_cvref_t<T>>()}},
                                                     GetAlignmentOfDBusType<std::remove_cvref_t<T>>(), std::move(buff),
                                                     &vTableInstance<T>);

          return variant;
        }
      }
      else if constexpr (IsDBusBasicStringlikeType<T>)
      {
        uint32_t length{};
        if constexpr (IsRawStringLiteral<T>)
        {
          // 'strlen()' is not safe, but we are depending on the user to pass null-terminated C strings if they pass C
          // strings
          length = strlen(value);
        }
        else
        {
          length = value.size();
        }

        // '- 1' because we need to store the null terminator
        if (length <= SMALL_BUFFER_SIZE - 1)
        {
          std::array<byte, SMALL_BUFFER_SIZE> buff{};
          if constexpr (IsRawStringLiteral<T>)
          {
            std::memcpy(buff.data(), value, length);
          }
          else
          {
            std::memcpy(buff.data(), value.data(), length);
          }

          variant.m_variantData.emplace<VariantData>(
              Signature{std::string{GetTypeSignature<std::remove_cvref_t<T>>()}},
              GetAlignmentOfDBusType<std::remove_cvref_t<T>>(), std::move(buff),
              &vTableInstance<char const*, std::remove_cvref_t<decltype(GetViewlikeTypeOf<std::decay_t<T>>())>>);

          return variant;
        }
      }

      // Nested variants don't get optimized
      variant.m_variantData.emplace<VariantData>(Signature{std::string{GetTypeSignature<std::remove_cvref_t<T>>()}},
                                                 GetAlignmentOfDBusType<std::remove_cvref_t<T>>(),
                                                 std::make_shared<std::decay_t<T>>(std::forward<T>(value)),
                                                 &vTableInstance<T>);
      return variant;
    }

    Variant(DeserializedVariantTag, Signature&& signature, std::vector<byte>&& data, std::vector<UnixFD> const& unixFDs)
      : m_variantData{std::monostate{}}
    {
      m_variantData.emplace<DeserializedVariantData>(std::move(signature),
                                                     std::make_shared<std::vector<byte>>(std::move(data)), unixFDs);
    }

    Variant(DeserializedVariantTag, Signature&& signature, std::array<byte, SMALL_BUFFER_SIZE>&& data,
            std::vector<UnixFD> const& unixFDs)
      : m_variantData{std::monostate{}}
    {
      m_variantData.emplace<DeserializedVariantData>(std::move(signature), std::move(data), unixFDs);
    }

    Variant(Variant const& other)
      : m_variantData(std::monostate{})
    {
      if (std::holds_alternative<VariantData>(other.m_variantData))
      {
        VariantData const& data = std::get<VariantData>(other.m_variantData);
        m_variantData.emplace<VariantData>(data.signature, data.dataAlignment, data.data, data.vTable);
      }
      else if (std::holds_alternative<DeserializedVariantData>(other.m_variantData))
      {
        DeserializedVariantData const& data = std::get<DeserializedVariantData>(other.m_variantData);
        m_variantData.emplace<DeserializedVariantData>(data.signature, data.data, data.unixFDs);
      }
    }

    Variant(Variant&& other) noexcept
      : m_variantData(std::move(other.m_variantData))
    {
    }
    Variant& operator=(Variant&& other) noexcept
    {
      m_variantData = std::move(other.m_variantData);
      return *this;
    }

    Variant& operator=(Variant const& other)
    {
      if (std::holds_alternative<VariantData>(other.m_variantData))
      {
        VariantData const& data = std::get<VariantData>(other.m_variantData);
        m_variantData.emplace<VariantData>(data.signature, data.dataAlignment, data.data, data.vTable);
      }
      else if (std::holds_alternative<DeserializedVariantData>(other.m_variantData))
      {
        DeserializedVariantData const& data = std::get<DeserializedVariantData>(other.m_variantData);
        m_variantData.emplace<DeserializedVariantData>(data.signature, data.data, data.unixFDs);
      }

      return *this;
    }

    Signature const& GetSignature() const
    {
      if (std::holds_alternative<VariantData>(m_variantData))
      {
        return std::get<VariantData>(m_variantData).signature;
      }
      else if (std::holds_alternative<DeserializedVariantData>(m_variantData))
      {
        return std::get<DeserializedVariantData>(m_variantData).signature;
      }
      else
      {
        throw std::runtime_error{"Variant is in an invalid state"};
      }
    }
    uint8_t GetDataAlignment() const
    {
      if (std::holds_alternative<VariantData>(m_variantData))
      {
        return std::get<VariantData>(m_variantData).dataAlignment;
      }
      else if (std::holds_alternative<DeserializedVariantData>(m_variantData))
      {
        return 1;  // Deserialized data alignment is 1
      }
      else
      {
        throw std::runtime_error{"Variant is in an invalid state"};
      }
    }

    void MarshalData(std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs) const
    {
      if (!std::holds_alternative<VariantData>(m_variantData))
      {
        throw std::runtime_error{"Cannot marshal a deserialized variant"};
      }

      VariantData const& data = std::get<VariantData>(m_variantData);

      // We marshal a variant by marshalling its signature followed by the data (with padding of course)
      // Add signature + padding to data type
      MarshalDBusTypeImpl(data.signature, dbusType, unixFDs);
      ApplyPadding(dbusType, data.dataAlignment);

      if (std::holds_alternative<std::shared_ptr<void>>(data.data))
      {
        data.vTable->marshalDataFunc(std::get<std::shared_ptr<void>>(data.data).get(), dbusType, unixFDs);
      }
      else
      {
        data.vTable->marshalDataFunc(std::get<std::array<byte, SMALL_BUFFER_SIZE>>(data.data).data(), dbusType,
                                     unixFDs);
      }
    }

    template <IsDBusType T>
    T UnmarshalData() const
    {
      if (!std::holds_alternative<DeserializedVariantData>(m_variantData))
      {
        throw VariantUnmarshalError{"Cannot unmarshal a non-deserialized variant"};
      }

      DeserializedVariantData const& data = std::get<DeserializedVariantData>(m_variantData);

      if (std::string{GetTypeSignature<T>()} != data.signature)
      {
        throw VariantUnmarshalError{
            std::format("Type signature mismatch when unmarshalling variant. Variant contains {} but we're trying to "
                        "deserialize {}",
                        data.signature.GetSignature(), std::string{GetTypeSignature<T>()})};
      }

      uint32_t arrPointer{};

      std::span<byte const> bytes;
      if (std::holds_alternative<std::shared_ptr<std::vector<byte>>>(data.data))
      {
        bytes = *std::get<std::shared_ptr<std::vector<byte>>>(data.data);
      }
      else
      {
        bytes = std::get<std::array<byte, SMALL_BUFFER_SIZE>>(data.data);
      }
      return UnmarshalDBusTypeImpl<T>(bytes, arrPointer, data.unixFDs);
    }

    bool operator==(Variant const& other) const noexcept
    {
      return m_variantData == other.m_variantData;
    }
  };

  class FastVariant
  {
   public:
    inline constexpr static uint32_t SMALL_BUFFER_SIZE = 8;

   private:
    struct VariantData
    {
      Signature signature;
      std::variant<std::array<byte, SMALL_BUFFER_SIZE>, std::string_view> data;
      VariantVTable const* vTable;
      uint8_t dataAlignment;
    };

    struct DeserializedVariantData
    {
      Signature signature;
      std::span<byte const> data;
    };

    std::variant<DeserializedVariantData, VariantData, std::monostate> m_variantData;

   public:
    FastVariant()
      : m_variantData{std::monostate{}}
    {
    }

    template <typename T>
    static FastVariant Create(T&& value)
    {
      FastVariant variant;
      if constexpr (std::is_trivially_copyable_v<std::remove_cvref_t<T>>)
      {
        static_assert(sizeof(std::remove_cvref_t<T>) <= SMALL_BUFFER_SIZE,
                      "FastVariant only supports simple types of up to 8 bytes");

        std::array<byte, SMALL_BUFFER_SIZE> buff{};
        std::memcpy(buff.data(), &value, sizeof(std::remove_cvref_t<T>));
        variant.m_variantData.emplace<VariantData>(Signature{std::string{GetTypeSignature<std::remove_cvref_t<T>>()}},
                                                   std::move(buff), &vTableInstance<T>,
                                                   GetAlignmentOfDBusType<std::remove_cvref_t<T>>());

        return variant;
      }
      else if constexpr (IsDBusBasicStringlikeType<T>)
      {
        variant.m_variantData.emplace<VariantData>(
            Signature{std::string{GetTypeSignature<std::remove_cvref_t<T>>()}}, std::string_view{value},
            &vTableInstance<char const*, std::remove_cvref_t<decltype(GetViewlikeTypeOf<std::decay_t<T>>())>>,
            GetAlignmentOfDBusType<std::remove_cvref_t<T>>());

        return variant;
      }
      else
      {
        static_assert(false, "FastVariant could not be created");
      }
    }

    FastVariant(DeserializedVariantTag, Signature&& signature, std::span<byte const>&& data)
      : m_variantData{std::monostate{}}
    {
      m_variantData.emplace<DeserializedVariantData>(std::move(signature), std::move(data));
    }

    FastVariant(FastVariant const& other)
      : m_variantData(std::monostate{})
    {
      if (std::holds_alternative<VariantData>(other.m_variantData))
      {
        VariantData const& data = std::get<VariantData>(other.m_variantData);
        m_variantData.emplace<VariantData>(data.signature, data.data, data.vTable, data.dataAlignment);
      }
      else if (std::holds_alternative<DeserializedVariantData>(other.m_variantData))
      {
        DeserializedVariantData const& data = std::get<DeserializedVariantData>(other.m_variantData);
        m_variantData.emplace<DeserializedVariantData>(data.signature, data.data);
      }
    }

    FastVariant(FastVariant&& other) noexcept
      : m_variantData(std::move(other.m_variantData))
    {
    }
    FastVariant& operator=(FastVariant&& other) noexcept
    {
      m_variantData = std::move(other.m_variantData);
      return *this;
    }

    FastVariant& operator=(FastVariant const& other)
    {
      if (std::holds_alternative<DeserializedVariantData>(other.m_variantData))
      {
        DeserializedVariantData const& data = std::get<DeserializedVariantData>(other.m_variantData);
        m_variantData.emplace<DeserializedVariantData>(data.signature, data.data);
      }

      return *this;
    }

    Signature const& GetSignature() const
    {
      return std::get<DeserializedVariantData>(m_variantData).signature;
    }

    uint8_t GetDataAlignment() const
    {
      return 1;  // Deserialized data alignment is 1
    }

    void MarshalData(std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs) const
    {
      VariantData const& data = std::get<VariantData>(m_variantData);

      // We marshal a variant by marshalling its signature followed by the data (with padding of course)
      // Add signature + padding to data type
      MarshalDBusTypeImpl(data.signature, dbusType, unixFDs);
      ApplyPadding(dbusType, data.dataAlignment);

      if (std::holds_alternative<std::array<byte, SMALL_BUFFER_SIZE>>(data.data))
      {
        data.vTable->marshalDataFunc(std::get<std::array<byte, SMALL_BUFFER_SIZE>>(data.data).data(), dbusType,
                                     unixFDs);
      }
      else
      {
        data.vTable->marshalDataFunc(std::get<std::string_view>(data.data).data(), dbusType, unixFDs);
      }
    }

    template <IsDBusType T>
    T UnmarshalData() const
    {
      DeserializedVariantData const& data = std::get<DeserializedVariantData>(m_variantData);

      if (std::string{GetTypeSignature<T>()} != data.signature)
      {
        throw VariantUnmarshalError{
            std::format("Type signature mismatch when unmarshalling variant. Variant contains {} but we're trying to "
                        "deserialize {}",
                        data.signature.GetSignature(), std::string{GetTypeSignature<T>()})};
      }

      uint32_t arrPointer{};
      return UnmarshalDBusTypeImpl<T>(data.data, arrPointer, {});
    }
  };

  constexpr HeaderField HEADER_FIELDS[] = {
      HeaderField{.decimalCode = HeaderFieldCode::INVALID,
                  .type = DBusTypeCodes::INVALID,
                  .requiredMessageType = {DBusMessageType::NONE, DBusMessageType::NONE}},
      HeaderField{.decimalCode = HeaderFieldCode::PATH,
                  .type = DBusTypeCodes::OBJECT_PATH,
                  .requiredMessageType = {DBusMessageType::METHOD_CALL, DBusMessageType::SIGNAL}},
      HeaderField{.decimalCode = HeaderFieldCode::INTERFACE,
                  .type = DBusTypeCodes::STRING,
                  .requiredMessageType = {DBusMessageType::SIGNAL, DBusMessageType::NONE}},
      HeaderField{.decimalCode = HeaderFieldCode::MEMBER,
                  .type = DBusTypeCodes::STRING,
                  .requiredMessageType = {DBusMessageType::METHOD_CALL, DBusMessageType::SIGNAL}},
      HeaderField{.decimalCode = HeaderFieldCode::ERROR_NAME,
                  .type = DBusTypeCodes::STRING,
                  .requiredMessageType = {DBusMessageType::ERROR, DBusMessageType::NONE}},
      HeaderField{.decimalCode = HeaderFieldCode::REPLY_SERIAL,
                  .type = DBusTypeCodes::UINT32,
                  .requiredMessageType = {DBusMessageType::ERROR, DBusMessageType::METHOD_RETURN}},
      HeaderField{.decimalCode = HeaderFieldCode::DESTINATION,
                  .type = DBusTypeCodes::STRING,
                  .requiredMessageType = {DBusMessageType::OPTIONAL, DBusMessageType::OPTIONAL}},
      HeaderField{.decimalCode = HeaderFieldCode::SENDER,
                  .type = DBusTypeCodes::STRING,
                  .requiredMessageType = {DBusMessageType::OPTIONAL, DBusMessageType::OPTIONAL}},
      HeaderField{.decimalCode = HeaderFieldCode::SIGNATURE,
                  .type = DBusTypeCodes::SIGNATURE,
                  .requiredMessageType = {DBusMessageType::OPTIONAL, DBusMessageType::OPTIONAL}},
      HeaderField{.decimalCode = HeaderFieldCode::UNIX_FDS,
                  .type = DBusTypeCodes::UINT32,
                  .requiredMessageType = {DBusMessageType::OPTIONAL, DBusMessageType::OPTIONAL}},
  };

  class DBusSerializationError : public std::runtime_error
  {
   public:
    using std::runtime_error::runtime_error;
  };

  template <IsDBusBasicFixedType T>
  void MarshalBasicFixedType(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    // Fixed Type
    if constexpr (std::is_same_v<T, bool>)
    {
      // Booleans are marshalled as uint32_t
      uint32_t boolConvertedVal{static_cast<uint32_t>(value ? 1 : 0)};
      dbusType.resize(dbusType.size() + sizeof(uint32_t), 0);
      std::memcpy(dbusType.data() + dbusType.size() - sizeof(uint32_t), &boolConvertedVal, sizeof(uint32_t));
    }
    else if constexpr (std::is_same_v<T, UnixFD>)
    {
      // Unix FDs are marshalled in the message body as a 'uint32_t' index for an out-of-band array
      // so, here we marshal the index while also then storing the actual Unix FD into the output
      // 'unixFDs' parameter

      // Marshal the index -> Current size of the 'unixFDs' array
      MarshalBasicFixedType<uint32_t>(static_cast<uint32_t>(unixFDs.size()), dbusType, unixFDs);

      // Add the UnixFD into the output array
      // We duplicate the FD here to ensure that the receiving client will receive a valid FD
      unixFDs.push_back(value.Duplicate());
    }
    else
    {
      dbusType.resize(dbusType.size() + sizeof(T), 0);
      std::memcpy(dbusType.data() + dbusType.size() - sizeof(T), &value, sizeof(T));
    }
  }

  template <IsDBusBasicStringlikeType T>
  void MarshalBasicStringlikeType(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    std::string_view str;
    if constexpr (IsRawStringLiteral<T>)
    {
      str = value;
    }
    else
    {
      str = std::string_view{value.data(), value.size()};
    }

    if (str.contains('\0')) [[unlikely]]
    {
      throw DBusSerializationError{"Strings sent over DBus cannot contain null terminator characters"};
    }

    size_t const size{str.size()};

    if constexpr (IsString<T> || std::is_same_v<T, ObjectPath> || std::is_same_v<T, DBusInterfaceName> ||
                  std::is_same_v<T, ObjectPathView> || std::is_same_v<T, DBusInterfaceNameView>)
    {
      // Encode the length as a uint32_t
      MarshalBasicFixedType(static_cast<uint32_t>(size), dbusType, unixFDs);
    }
    else  // Signature
    {
      // Encode the length as a uint8_t
      MarshalBasicFixedType(static_cast<uint8_t>(size), dbusType, unixFDs);
    }

    size_t const oldSize{dbusType.size()};
    dbusType.resize(dbusType.size() + size + 1, 0);
    std::memcpy(dbusType.data() + oldSize, str.data(), size);
  }

  template <IsDBusMultipleCompleteTypes T, size_t I, size_t MaxI>
  void MarshalBasicMultipleCompleteTypes(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    using ElemType = typename std::tuple_element_t<I, typename T::type>;

    MarshalDBusTypeImpl<ElemType>(std::get<I>(value.GetTypes()), dbusType, unixFDs);

    if constexpr (I < MaxI - 1)
    {
      using NextElemType = typename std::tuple_element_t<I + 1, typename T::type>;
      ApplyPadding(dbusType, GetAlignmentOfDBusType<NextElemType>());
    }
  }

  template <IsDBusMultipleCompleteTypes T>
  void MarshalBasicMultipleCompleteTypes(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    [&dbusType, &value, &unixFDs]<size_t... Is>(std::index_sequence<Is...>)
    {
      (MarshalBasicMultipleCompleteTypes<T, Is, std::tuple_size_v<typename T::type>>(value, dbusType, unixFDs), ...);
    }(std::make_index_sequence<std::tuple_size_v<typename T::type>>{});
  }

  template <IsDBusBasicType T>
  void MarshalBasicType(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    if constexpr (IsDBusBasicFixedType<T>)
    {
      MarshalBasicFixedType(value, dbusType, unixFDs);
    }
    else if constexpr (IsDBusBasicStringlikeType<T>)
    {
      MarshalBasicStringlikeType(value, dbusType, unixFDs);
    }
    else
    {
      MarshalBasicMultipleCompleteTypes(value, dbusType, unixFDs);
    }
  }

  template <IsDBusArray T>
  void MarshalDBusArray(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    using ContainedType = typename T::value_type;

    // std::vector<bool> has no `data()` member ...
    if constexpr (IsDBusBasicFixedType<ContainedType> && !std::is_same_v<ContainedType, bool> &&
                  !std::is_same_v<ContainedType, UnixFD>)
    {
      MarshalBasicFixedType<uint32_t>(value.size() * sizeof(ContainedType), dbusType, unixFDs);
      ApplyPadding(dbusType, GetAlignmentOfDBusType<ContainedType>());
      dbusType.insert(dbusType.end(), reinterpret_cast<byte const*>(value.data()),
                      reinterpret_cast<byte const*>(value.data()) + value.size() * sizeof(ContainedType));
    }
    else
    {
      uint8_t const alignment = GetAlignmentOfDBusType<ContainedType>();

      // Marshal a temporary u32, we'll replace it with the actual size later
      MarshalBasicFixedType(0, dbusType, unixFDs);
      size_t sizePos{dbusType.size() - sizeof(uint32_t)};

      ApplyPadding(dbusType, alignment);
      uint32_t beginDataPos{static_cast<uint32_t>(dbusType.size())};

      for (auto const& [index, elem] : std::views::enumerate(value))
      {
        MarshalDBusTypeImpl(elem, dbusType, unixFDs);
        if (index < static_cast<int32_t>(value.size()) - 1)
        {
          // Not last element, so add padding if required
          ApplyPadding(dbusType, alignment);
        }
      }

      uint32_t arrSize{static_cast<uint32_t>(dbusType.size() - beginDataPos)};

      if (arrSize >= 1 << 26)
      {
        throw std::length_error{"DBus Arrays cannot exceed a size of 64 MiB"};
      }

      // Write the correct array length now
      std::memcpy(dbusType.data() + sizePos, &arrSize, sizeof(uint32_t));
    }
  }

  template <IsDBusStruct T, size_t I, size_t MaxI>
  void MarshalDBusStruct(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    using ElemType = typename std::tuple_element_t<I, T>;

    MarshalDBusTypeImpl<ElemType>(std::get<I>(value), dbusType, unixFDs);

    if constexpr (I < MaxI - 1)
    {
      using NextElemType = typename std::tuple_element_t<I + 1, T>;
      if constexpr (IsDBusMap<NextElemType>)
      {
        ApplyPadding(dbusType, GetAlignmentOfDBusType<uint32_t>());
      }
      else
      {
        ApplyPadding(dbusType, GetAlignmentOfDBusType<NextElemType>());
      }
    }
  }

  template <IsDBusStruct T>
  void MarshalDBusStruct(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    constexpr size_t structSize{std::tuple_size_v<T>};

    [&dbusType, &value, &unixFDs]<size_t... Is>(std::index_sequence<Is...>)
    { (MarshalDBusStruct<T, Is, structSize>(value, dbusType, unixFDs), ...); }(std::make_index_sequence<structSize>{});
  }

  template <IsDBusType T>
  void MarshalDBusMap(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    // DBus dictionaries are defined as an Array of Dictionary Entries which are just Structs.
    // Therefore they're marshalled similar to Arrays of Structs

    // DBus Spec requires that the key of a map must be a DBus Basic Type
    static_assert(IsDBusBasicType<typename T::key_type>, "DBus Maps can only have DBus Basic Types as keys");

    uint8_t const alignment{GetAlignmentOfDBusType<T>()};

    std::vector<byte> tempBuffer;

    for (auto it{value.cbegin()}; it != value.cend(); ++it)
    {
      if (it != value.cbegin())
      {
        ApplyPadding(tempBuffer, alignment);
      }

      MarshalDBusTypeImpl(it->first, tempBuffer, unixFDs);

      if constexpr (IsDBusMap<typename T::mapped_type>)
      {
        // uint32_t because maps are arrays so pad to the array.
        ApplyPadding(tempBuffer, GetAlignmentOfDBusType<uint32_t>());
      }
      else
      {
        ApplyPadding(tempBuffer, GetAlignmentOfDBusType<typename T::mapped_type>());
      }

      MarshalDBusTypeImpl(it->second, tempBuffer, unixFDs);
    }

    // First we marshal a uint32_t fiving the length of the array (in bytes), followed by padding to the array's element
    // type boundary
    MarshalBasicFixedType(static_cast<uint32_t>(tempBuffer.size()), dbusType, unixFDs);

    ApplyPadding(dbusType, alignment);

#if __cpp_lib_containers_ranges
    dbusType.append_range(std::move(tempBuffer));
#else
    dbusType.insert(dbusType.end(), tempBuffer.begin(), tempBuffer.end());
#endif

    // Make sure we pad even if our map is empty
    if (value.empty())
    {
      ApplyPadding(dbusType, alignment);
    }
  }

  template <IsDBusVariant T>
  void MarshalDBusVariant(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    value.MarshalData(dbusType, unixFDs);
  }

  template <IsDBusContainer T>
  void MarshalDBusContainer(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    if constexpr (IsDBusArray<T>)
    {
      MarshalDBusArray(value, dbusType, unixFDs);
    }
    else if constexpr (IsDBusStruct<T>)
    {
      MarshalDBusStruct(value, dbusType, unixFDs);
    }
    else if constexpr (IsDBusMap<T>)
    {
      MarshalDBusMap(value, dbusType, unixFDs);
    }
    else if constexpr (IsDBusVariant<T> || IsDBusFastVariant<T>)
    {
      MarshalDBusVariant(value, dbusType, unixFDs);
    }
    else
    {
      Logger logger{.logLevel = LogLevel::FATAL};
      LOG_FATAL(logger, "Trying to marshal type '{}' which is not a known DBus container type", ConstexprTypeName<T>());
      throw InternalError{
          std::format("Trying to marshal type '{}' which is not a known DBus container type", ConstexprTypeName<T>())};
    }
  }

  template <IsDBusType T>
  void MarshalDBusTypeImpl(T const& value, std::vector<byte>& dbusType, std::vector<UnixFD>& unixFDs)
  {
    if constexpr (IsDBusBasicType<T>)
    {
      MarshalBasicType(value, dbusType, unixFDs);
    }
    else if constexpr (IsDBusContainer<T>)
    {
      MarshalDBusContainer(value, dbusType, unixFDs);
    }
    else
    {
      static_assert(false, "Trying to marshal an unknown type");
    }
  }

  template <IsDBusType T>
  std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType(T const& value)
  {
    std::vector<byte> dbusType{};
    std::vector<UnixFD> unixFDs{};
    MarshalDBusTypeImpl(value, dbusType, unixFDs);
    return std::make_pair(std::move(dbusType), std::move(unixFDs));
  }

  // This function should NEVER be used outside of testing code or in VERY specific circumstances
  template <IsDBusType T>
  std::vector<byte> MarshalDBusTypeNoUnixFD(T const& value)
  {
    std::vector<byte> dbusType{};
    std::vector<UnixFD> unixFDs{};
    MarshalDBusTypeImpl(value, dbusType, unixFDs);
    return dbusType;
  }

  class DBusDeserializationError : public std::runtime_error
  {
   public:
    using std::runtime_error::runtime_error;
  };

  class DBusMalformedInputError : public std::runtime_error
  {
   public:
    using std::runtime_error::runtime_error;
  };

  class DBusInvalidSignatureError : public std::runtime_error
  {
   public:
    using std::runtime_error::runtime_error;
  };

  template <IsDBusBasicFixedType T>
  T UnmarshalDBusBasicFixedType(std::span<byte const> dbusType, uint32_t& arrPointer,
                                std::vector<UnixFD> const& unixFDs)
  {
    constexpr uint32_t minSize{std::is_same_v<T, bool> ? sizeof(uint32_t) : sizeof(T)};

    if (minSize > (dbusType.size() - arrPointer)) [[unlikely]]
    {
      throw DBusMalformedInputError{
          std::format("Trying to deserialize {} but the incoming buffer (total size: {}) has only {} bytes remaining "
                      "while we need {} bytes",
                      ConstexprTypeName<T>(), dbusType.size(), dbusType.size() - arrPointer, minSize)};
    }

    T value{};
    if constexpr (std::is_same_v<T, bool>)
    {
      uint32_t boolValue{};
      std::memcpy(&boolValue, dbusType.data() + arrPointer, sizeof(uint32_t));
      value = boolValue == 1;

      arrPointer += sizeof(uint32_t);
    }
    else if constexpr (std::is_same_v<T, UnixFD>)
    {
      // Unix FDs are stored as a u32 index in the message body referencing the out-of-band Unix FD array
      // So, first, get the index
      uint32_t index{UnmarshalDBusBasicFixedType<uint32_t>(dbusType, arrPointer, unixFDs)};

      // Next, we can return this unix FD
      if (index >= unixFDs.size()) [[unlikely]]
      {
        LOG_FATAL(LOGGER,
                  "Trying to deserialize a Unix FD with index '{}' that is not present in our out-of-band data! Only "
                  "received '{}' FDs out-of-band",
                  index, unixFDs.size());
        throw DBusMalformedInputError{std::format(
            "Trying to deserialize a Unix FD with index '{}' that is not present in our out-of-band data! Only "
            "received '{}' FDs out-of-band",
            index, unixFDs.size())};
      }

      return unixFDs[index];
    }
    else
    {
      std::memcpy(&value, dbusType.data() + arrPointer, sizeof(T));

      arrPointer += sizeof(T);
    }

    return value;
  }

  template <IsDBusBasicStringlikeType T>
  T UnmarshalDBusBasicStringlikeType(std::span<byte const> dbusType, uint32_t& arrPointer,
                                     std::vector<UnixFD> const& unixFDs)
  {
    uint32_t strLength{};
    if constexpr (IsString<T> || std::is_same_v<T, ObjectPath> || std::is_same_v<T, DBusInterfaceName> ||
                  std::is_same_v<T, ObjectPathView> || std::is_same_v<T, DBusInterfaceNameView>)
    {
      strLength = UnmarshalDBusBasicFixedType<uint32_t>(dbusType, arrPointer, unixFDs);
    }
    else
    {
      // Signature needs to unmarshal a u8
      strLength = static_cast<uint32_t>(UnmarshalDBusBasicFixedType<uint8_t>(dbusType, arrPointer, unixFDs));
    }

    if (strLength >= (dbusType.size() - arrPointer))
    {
      throw DBusMalformedInputError{
          std::format("Trying to deserialize {} with a claimed {} byte length, but the incoming buffer (total size: "
                      "{}) has only {} bytes remaining",
                      ConstexprTypeName<T>(), strLength, dbusType.size(), dbusType.size() - arrPointer)};
    }

    T str{reinterpret_cast<char const*>(dbusType.data()) + arrPointer, strLength};

    // + 1 to also skip the null terminator
    arrPointer += strLength + 1;

    return str;
  }

  template <IsDBusMultipleCompleteTypes T, size_t I, size_t MaxI>
  auto UnmarshalDBusBasicMultipleCompleteTypes(std::span<byte const> dbusType, uint32_t& arrPointer,
                                               std::vector<UnixFD> const& unixFDs)
  {
    using ElemType = typename std::tuple_element_t<I, typename T::type>;

    ElemType elem = UnmarshalDBusTypeImpl<ElemType>(dbusType, arrPointer, unixFDs);

    if constexpr (I < MaxI - 1)
    {
      using NextElemType = typename std::tuple_element_t<I + 1, typename T::type>;
      SkipPadding(arrPointer, GetAlignmentOfDBusType<NextElemType>());
    }

    return elem;
  }

  template <IsDBusMultipleCompleteTypes T>
  T UnmarshalDBusBasicMultipleCompleteTypes(std::span<byte const> dbusType, uint32_t& arrPointer,
                                            std::vector<UnixFD> const& unixFDs)
  {
    return [&dbusType, &arrPointer, &unixFDs]<size_t... Is>(std::index_sequence<Is...>) -> T
    {
      return T{UnmarshalDBusBasicMultipleCompleteTypes<T, Is, std::tuple_size_v<typename T::type>>(dbusType, arrPointer,
                                                                                                   unixFDs)...};
    }(std::make_index_sequence<std::tuple_size_v<typename T::type>>{});
  }

  template <IsDBusBasicType T>
  T UnmarshalDBusBasicType(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    if constexpr (IsDBusBasicFixedType<T>)
    {
      return UnmarshalDBusBasicFixedType<T>(dbusType, arrPointer, unixFDs);
    }
    else if constexpr (IsDBusBasicStringlikeType<T>)
    {
      return UnmarshalDBusBasicStringlikeType<T>(dbusType, arrPointer, unixFDs);
    }
    else
    {
      return UnmarshalDBusBasicMultipleCompleteTypes<T>(dbusType, arrPointer, unixFDs);
    }
  }

  template <IsDBusArray T>
  T UnmarshalDBusArray(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    uint32_t const arrLength{UnmarshalDBusBasicFixedType<uint32_t>(dbusType, arrPointer, unixFDs)};

    if (arrLength >= 1 << 26) [[unlikely]]
    {
      throw std::length_error{"DBus Arrays cannot exceed a size of 64 MiB"};
    }

    // Remove any potential padding
    SkipPadding(arrPointer, GetAlignmentOfDBusType<typename T::value_type>());

    T vec{};
    if constexpr (IsDBusBasicFixedType<typename T::value_type>)
    {
      if constexpr (detail::IsArray<T>::value)
      {
        if (arrLength / sizeof(typename T::value_type) > vec.size())
        {
          throw DBusDeserializationError{std::format(
              "Trying to deserialize array with fixed length '{}' but received array has '{}' bytes too "
              "many. Is your array the correct length?",
              vec.size(), (arrLength / sizeof(typename T::value_type) - vec.size()) * sizeof(typename T::value_type))};
        }

        if (arrLength / sizeof(typename T::value_type) < vec.size())
        {
          throw DBusDeserializationError{
              std::format("Fully deserialized received array with '{}' elements, but the provided fixed array expects "
                          "'{}' elements. Is your array the correct length?",
                          arrLength / sizeof(typename T::value_type), vec.size())};
        }
      }

      if (arrPointer + arrLength > dbusType.size()) [[unlikely]]
      {
        throw DBusMalformedInputError{
            std::format("Trying to deserialize {} with a claimed {} byte length, but the incoming buffer (total size: "
                        "{}) has only {} bytes remaining",
                        ConstexprTypeName<T>(), arrLength, dbusType.size(), dbusType.size() - arrPointer)};
      }

      if constexpr (!detail::IsArray<T>::value)
      {
        vec.resize(arrLength / sizeof(typename T::value_type));
      }

      if (arrLength > 0)
      {
        std::memcpy(vec.data(), dbusType.data() + arrPointer, arrLength);
      }
      arrPointer += arrLength;
    }
    else
    {
      uint32_t index{};

      // Since the only thing we know for strings is how long the entire array is, we just keep unmarshalling strings
      // until we reach the end of the array
      uint32_t bytesRead{};
      while (bytesRead < arrLength)
      {
        if (arrPointer >= dbusType.size()) [[unlikely]]
        {
          throw DBusMalformedInputError{std::format(
              "Trying to deserialize {} with a claimed {} byte length, but the incoming buffer (total size: "
              "{}) has only {} bytes remaining",
              ConstexprTypeName<T>(), arrLength, dbusType.size(), dbusType.size() - arrPointer)};
        }

        uint32_t oldPointer{arrPointer};
        if constexpr (detail::IsArray<T>::value)
        {
          // First check if the user was correct about the fixed array's length
          if (index >= vec.size())
          {
            throw DBusDeserializationError{
                std::format("Trying to deserialize array with fixed length '{}' but received array has '{}' bytes too "
                            "many. Is your array the correct length?",
                            vec.size(), arrLength - bytesRead)};
          }

          vec[index++] = UnmarshalDBusTypeImpl<typename T::value_type>(dbusType, arrPointer, unixFDs);
        }
        else
        {
          vec.push_back(UnmarshalDBusTypeImpl<typename T::value_type>(dbusType, arrPointer, unixFDs));
        }
        bytesRead += (arrPointer - oldPointer);

        if (bytesRead < arrLength)
        {
          oldPointer = arrPointer;
          SkipPadding(arrPointer, GetAlignmentOfDBusType<typename T::value_type>());
          bytesRead += arrPointer - oldPointer;  // Remove any potential padding
        }
      }

      if constexpr (detail::IsArray<T>::value)
      {
        if (index < vec.size())
        {
          throw DBusDeserializationError{
              std::format("Fully deserialized received array with '{}' elements, but the provided fixed array expects "
                          "'{}' elements. Is your array the correct length?",
                          index, vec.size())};
        }
      }
    }

    return vec;
  }

  template <IsDBusStruct T, size_t I, size_t MaxI>
  auto UnmarshalDBusStruct(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    using ElemType = typename std::tuple_element_t<I, T>;

    ElemType elem = UnmarshalDBusTypeImpl<ElemType>(dbusType, arrPointer, unixFDs);

    if constexpr (I < MaxI - 1)
    {
      using NextElemType = typename std::tuple_element_t<I + 1, T>;
      if constexpr (IsDBusMap<NextElemType>)
      {
        SkipPadding(arrPointer, GetAlignmentOfDBusType<uint32_t>());
      }
      else
      {
        SkipPadding(arrPointer, GetAlignmentOfDBusType<NextElemType>());
      }
    }

    return elem;
  }

  template <IsDBusStruct T>
  T UnmarshalDBusStruct(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    return [&dbusType, &arrPointer, &unixFDs]<size_t... Is>(std::index_sequence<Is...>) -> T
    {
      return T{UnmarshalDBusStruct<T, Is, std::tuple_size_v<T>>(dbusType, arrPointer, unixFDs)...};
    }(std::make_index_sequence<std::tuple_size_v<T>>{});
  }

  template <IsDBusMap T>
  T UnmarshalDBusMap(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    using KeyT = typename T::key_type;
    using MappedT = typename T::mapped_type;

    uint32_t const mapLength{UnmarshalDBusTypeImpl<uint32_t>(dbusType, arrPointer, unixFDs)};

    uint8_t const mapAlignment{GetAlignmentOfDBusType<T>()};
    uint8_t valueAlignment{};
    if constexpr (IsDBusMap<MappedT>)
    {
      // uint32_t because maps are arrays so alignment is of the array.
      valueAlignment = GetAlignmentOfDBusType<uint32_t>();
    }
    else
    {
      valueAlignment = GetAlignmentOfDBusType<MappedT>();
    }

    uint32_t oldArrPointer{arrPointer};
    // Remove the padding between the leading uint32_t and our DICT_ENTRY
    SkipPadding(arrPointer, mapAlignment);

    T map{};

    // It's hard to tell how many elements are in a map because of the padding requirements, so just read our map until
    // we've read its full length
    if (mapLength == 0)
    {
      // When we have no elements in our map, we pad until the 8 byte boundary
      SkipPadding(arrPointer, GetAlignmentOfDBusType<T>());
    }
    else
    {
      uint32_t bytesRead{};
      while (bytesRead < mapLength)
      {
        oldArrPointer = arrPointer;
        KeyT key{UnmarshalDBusTypeImpl<KeyT>(dbusType, arrPointer, unixFDs)};

        SkipPadding(arrPointer, valueAlignment);

        MappedT value{UnmarshalDBusTypeImpl<MappedT>(dbusType, arrPointer, unixFDs)};

        map.emplace(std::move(key), std::move(value));

        // Update how much we read
        bytesRead += arrPointer - oldArrPointer;

        if (bytesRead < mapLength)
        {
          oldArrPointer = arrPointer;

          // DICT_ENTRY is a struct, so just take our T's alignment (which is guaranteed to be 8)
          AddPaddingToSize(arrPointer, mapAlignment);

          // Update how much we read
          bytesRead += arrPointer - oldArrPointer;
        }
      }
    }

    return map;
  }

  template <IsDBusVariant T>
  T UnmarshalDBusVariant(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    Signature signature{UnmarshalDBusTypeImpl<Signature>(dbusType, arrPointer, unixFDs)};
    std::string sig{signature.GetSignature()};
    uint32_t oldArrPointer{arrPointer};
    SkipPadding(oldArrPointer, GetAlignmentOfSignature(sig[0]));

    for (uint32_t i{}; i < sig.size(); ++i)
    {
      DBusTypeCodes typeCode = static_cast<DBusTypeCodes>(sig[i]);
      if (typeCode != DBusTypeCodes::STRUCT_END && typeCode != DBusTypeCodes::DICT_END)
      {
        SkipPadding(arrPointer, GetAlignmentOfSignature(sig[i]));
      }

      if (IsDBusBasicFixedTypeCode(sig[i]))
      {
        uint32_t typeSize{GetAlignmentOfSignature(sig[i])};
        arrPointer += typeSize;
      }
      else if (IsDBusBasicStringlikeTypeCode(sig[i]))
      {
        uint32_t strSize{};
        if (typeCode == DBusTypeCodes::SIGNATURE)
        {
          // read u8, then skip the rest of the string
          strSize = UnmarshalDBusTypeImpl<uint8_t>(dbusType, arrPointer, unixFDs);
        }
        else
        {
          // read u32, then skip the rest of the string
          strSize = UnmarshalDBusTypeImpl<uint32_t>(dbusType, arrPointer, unixFDs);
        }
        arrPointer += strSize + 1;
      }
      else
      {
        switch (typeCode)
        {
          case DBusTypeCodes::STRUCT_BEGIN:
            break;  // Nothing special, just handle the types as they come in
          case DBusTypeCodes::STRUCT_END:
            break;  // Nothing special, just handle the types as they come in
          case DBusTypeCodes::ARRAY:
          {
            // Read array size as u32 and skip the rest of the array
            uint32_t arrSize = UnmarshalDBusTypeImpl<uint32_t>(dbusType, arrPointer, unixFDs);
            // We increment 'i' here to get our actual array element
            SkipPadding(arrPointer, GetAlignmentOfSignature(sig[i + 1]));
            arrPointer += arrSize;

            if (static_cast<DBusTypeCodes>(sig[i + 1]) != DBusTypeCodes::DICT_BEGIN)
            {
              ++i;
            }
          }
          break;
          case DBusTypeCodes::DICT_BEGIN:
            // Skip the signature until we get to DICT_END
            while (static_cast<DBusTypeCodes>(sig[i]) != DBusTypeCodes::DICT_END && i < sig.size())
            {
              ++i;
            }
            break;
          case DBusTypeCodes::DICT_END:
            // ARRAY case takes care of dictionaries
            break;
          case DBusTypeCodes::VARIANT:
          {
            // Read the Signature
            Signature tempSig = UnmarshalDBusTypeImpl<Signature>(dbusType, arrPointer, unixFDs);
            // Add the signature to our signature here, just so we can parse it as well
            sig.insert(i + 1, tempSig.GetSignature());
          }
          break;
          default:
            break;
        }
      }
    }

    uint32_t size{arrPointer - oldArrPointer};

    T variant;

    if constexpr (IsDBusFastVariant<T>)
    {
      variant = T{deserialized_variant_tag, std::move(signature),
                  std::span<byte const>{dbusType.begin() + oldArrPointer, dbusType.begin() + oldArrPointer + size}};
    }
    else
    {
      if (size > Variant::SMALL_BUFFER_SIZE)
      {
#if __cpp_lib_ranges_to_container
        variant = T{deserialized_variant_tag, std::move(signature),
                    std::move(std::ranges::to<std::vector>(dbusType | std::views::drop(oldArrPointer) |
                                                           std::views::take(size))),
                    unixFDs};
#else
        variant =
            T{deserialized_variant_tag, std::move(signature),
              std::vector<byte>(dbusType.begin() + oldArrPointer, dbusType.begin() + oldArrPointer + size), unixFDs};
#endif
      }
      else
      {
        std::array<byte, Variant::SMALL_BUFFER_SIZE> arr;
        std::memcpy(arr.data(), dbusType.data() + oldArrPointer, size);
        variant = T{deserialized_variant_tag, std::move(signature), std::move(arr), unixFDs};
      }
    }

    return variant;
  }

  template <IsDBusContainer T>
  T UnmarshalDBusContainer(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    if constexpr (IsDBusArray<T>)
    {
      return UnmarshalDBusArray<T>(dbusType, arrPointer, unixFDs);
    }
    else if constexpr (IsDBusStruct<T>)
    {
      return UnmarshalDBusStruct<T>(dbusType, arrPointer, unixFDs);
    }
    else if constexpr (IsDBusMap<T>)
    {
      return UnmarshalDBusMap<T>(dbusType, arrPointer, unixFDs);
    }
    else if constexpr (IsDBusVariant<T>)
    {
      return UnmarshalDBusVariant<T>(dbusType, arrPointer, unixFDs);
    }
  }

  template <IsDBusType T>
  T UnmarshalDBusTypeImpl(std::span<byte const> dbusType, uint32_t& arrPointer, std::vector<UnixFD> const& unixFDs)
  {
    if constexpr (IsDBusBasicType<T>)
    {
      return UnmarshalDBusBasicType<T>(dbusType, arrPointer, unixFDs);
    }
    else
    {
      return UnmarshalDBusContainer<T>(dbusType, arrPointer, unixFDs);
    }
  }

  template <IsDBusType T>
  T UnmarshalDBusType(std::span<byte const> dbusType, std::string const& signature, uint32_t& arrPointer,
                      std::vector<UnixFD> const& unixFDs)
  {
    if (!IsDBusTypeCode(signature))
    {
      throw DBusInvalidSignatureError{std::format("Signature '{}' contains unknown DBus Type Codes.", signature)};
    }

    if (!AreDBusTypeCodeBracketsEven(signature))
    {
      throw DBusInvalidSignatureError{
          std::format("Signature '{}' is incorrect and contains an uneven amount of brackets", signature)};
    }

    if (signature != GetTypeSignature<T>())
    {
      throw DBusInvalidSignatureError{std::format("Type {} (signature: '{}') and Signature {} do not match.",
                                                  ConstexprTypeName<T>(), std::string{GetTypeSignature<T>()},
                                                  signature)};
    }

    return UnmarshalDBusTypeImpl<T>(dbusType, arrPointer, unixFDs);
  }

  template <IsDBusType T>
    requires(!IsRawStringLiteral<std::decay_t<T>>)
  T UnmarshalDBusTypeNoUnixFD(std::vector<byte> const& dbusType, std::string const& signature)
  {
    uint32_t arrPointer{};
    T value{UnmarshalDBusType<T>(dbusType, signature, arrPointer, {})};

    if (arrPointer != dbusType.size()) [[unlikely]]
    {
      throw DBusMalformedInputError{
          std::format("Deserialized {} but the incoming buffer (total size: {}) has {} bytes remaining",
                      ConstexprTypeName<T>(), dbusType.size(), dbusType.size() - arrPointer)};
    }

    return value;
  }

  template <IsDBusType T>
    requires(!IsRawStringLiteral<std::decay_t<T>>)
  T UnmarshalDBusType(std::span<byte const> dbusType, std::string const& signature)
  {
    uint32_t arrPointer{};
    T value{UnmarshalDBusType<T>(dbusType, signature, arrPointer, {})};

    if (arrPointer != dbusType.size()) [[unlikely]]
    {
      throw DBusMalformedInputError{
          std::format("Deserialized {} but the incoming buffer (total size: {}) has {} bytes remaining",
                      ConstexprTypeName<T>(), dbusType.size(), dbusType.size() - arrPointer)};
    }

    return value;
  }

  template <IsDBusType T>
    requires(!IsRawStringLiteral<std::decay_t<T>>)
  T UnmarshalDBusType(std::span<byte const> dbusType, std::string const& signature, std::vector<UnixFD> const& unixFDs)
  {
    uint32_t arrPointer{};
    T value{UnmarshalDBusType<T>(dbusType, signature, arrPointer, unixFDs)};

    if (arrPointer != dbusType.size()) [[unlikely]]
    {
      throw DBusMalformedInputError{
          std::format("Deserialized {} but the incoming buffer (total size: {}) has {} bytes remaining",
                      ConstexprTypeName<T>(), dbusType.size(), dbusType.size() - arrPointer)};
    }

    return value;
  }

  extern template class MultipleCompleteTypes<std::string>;
  extern template class MultipleCompleteTypes<std::string, std::string>;
  extern template class MultipleCompleteTypes<std::string, std::string, Variant>;
  extern template class MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t>;

  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<bool>(bool const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint8_t>(uint8_t const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint16_t>(uint16_t const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<int16_t>(int16_t const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint32_t>(uint32_t const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<int32_t>(int32_t const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint64_t>(uint64_t const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<int64_t>(int64_t const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<float>(float const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<double>(double const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::string>(std::string const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::string_view>(
      std::string_view const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<char const*>(char const* const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<Variant>(Variant const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<Signature>(Signature const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<ObjectPath>(ObjectPath const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<DBusInterfaceName>(
      DBusInterfaceName const&);

  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<bool>>(
      std::vector<bool> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint8_t>>(
      std::vector<uint8_t> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint16_t>>(
      std::vector<uint16_t> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<int16_t>>(
      std::vector<int16_t> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint32_t>>(
      std::vector<uint32_t> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<int32_t>>(
      std::vector<int32_t> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint64_t>>(
      std::vector<uint64_t> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<int64_t>>(
      std::vector<int64_t> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<float>>(
      std::vector<float> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<double>>(
      std::vector<double> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<std::string>>(
      std::vector<std::string> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<std::string_view>>(
      std::vector<std::string_view> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<char const*>>(
      std::vector<char const*> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<Variant>>(
      std::vector<Variant> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<Signature>>(
      std::vector<Signature> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<ObjectPath>>(
      std::vector<ObjectPath> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<DBusInterfaceName>>(
      std::vector<DBusInterfaceName> const&);

  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::map<std::string, std::string>>(
      std::map<std::string, std::string> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::map<std::string, Variant>>(
      std::map<std::string, Variant> const&);

  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<MultipleCompleteTypes<std::string>>(
      MultipleCompleteTypes<std::string> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<
      MultipleCompleteTypes<std::string, std::string>>(MultipleCompleteTypes<std::string, std::string> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>>
  MarshalDBusType<MultipleCompleteTypes<std::string, std::string, Variant>>(
      MultipleCompleteTypes<std::string, std::string, Variant> const&);
  extern template std::pair<std::vector<byte>, std::vector<UnixFD>>
  MarshalDBusType<MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t>>(
      MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t> const&);
}  // namespace cxxbus

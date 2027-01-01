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

#include "IncomingDBusMessage.h"

#include <sys/types.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <variant>

#include "DBus.h"
#include "DBusTypes.h"
#include "magic_enum.hpp"

namespace cxxbus
{
  namespace
  {
    template <typename T, typename U>
    T GetFromVariant(U const& variant, T errValue)
    {
      if (std::holds_alternative<T>(variant))
      {
        return std::get<T>(variant);
      }

      return T{errValue};
    }

    DBusMessageHeader::ReplyData UnmarshalDBusHeader(std::span<byte const> dbusMessage, uint32_t serial,
                                                     DBusMessageType messageType, uint32_t headerFieldLength,
                                                     uint32_t messageLength)
    {
      if (dbusMessage.front() != 'l')
      {
        LOG_FATAL(LOGGER, "CxxBus does not support big-endian messages...");
        throw InternalError{"CxxBus does not support big-endian messages... Support to be added"};
      }

      uint32_t arrPointer{FIRST_HEADER_PART_SIZE - sizeof(uint32_t)};

      std::array<std::variant<std::monostate, std::string_view, DBusInterfaceNameView, ObjectPathView, SignatureView,
                              uint32_t>,
                 10>
          headerFields{};  // 10 header fields including 'INVALID' which we don't care about

      uint32_t const arrLength{UnmarshalDBusType<uint32_t>(dbusMessage, "u", arrPointer, {})};

      // Parse the header fields as we go rather than later having to search through our array
      while (true)
      {
        auto const [code, data] =
            UnmarshalDBusType<std::tuple<uint8_t, FastVariant>>(dbusMessage, "(yv)", arrPointer, {});
        switch (static_cast<HeaderFieldCode>(code))
        {
          case HeaderFieldCode::DESTINATION:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<std::string_view>();
            break;
          case HeaderFieldCode::ERROR_NAME:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<std::string_view>();
            break;
          case HeaderFieldCode::INTERFACE:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<DBusInterfaceNameView>();
            break;
          case HeaderFieldCode::MEMBER:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<std::string_view>();
            break;
          case HeaderFieldCode::PATH:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<ObjectPathView>();
            break;
          case HeaderFieldCode::REPLY_SERIAL:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<uint32_t>();
            break;
          case HeaderFieldCode::SENDER:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<std::string_view>();
            break;
          case HeaderFieldCode::SIGNATURE:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<SignatureView>();
            break;
          case HeaderFieldCode::UNIX_FDS:
            headerFields[static_cast<uint8_t>(code) - 1] = data.UnmarshalData<uint32_t>();
            break;
          case HeaderFieldCode::INVALID:
          case HeaderFieldCode::NONE:
            LOG_ERROR(LOGGER, "DBus Message contains an invalid header field code: {}", code);
            throw DBusMalformedInputError{std::format("DBus message contains an invalid header field code: {}", code)};
            break;
        }

        AddPaddingToSize(arrPointer, 8);  // Structs are always aligned to 8-byte boundaries
        if ((arrPointer - FIRST_HEADER_PART_SIZE) >= arrLength)
        {
          break;
        }
      }

      for (auto const& [index, field] : std::views::enumerate(HEADER_FIELDS))
      {
        // if (field.requiredMessageType[0] == messageType || field.requiredMessageType[1] == messageType)
        if (std::ranges::contains(field.requiredMessageType, messageType) && headerFields[index - 1].index() == 0)
        {
          // This field is required for this type of message but the headerfield was not provided
          LOG_ERROR(LOGGER, "Incoming DBus message is missing the required '{}' header field",
                    magic_enum::enum_name(field.decimalCode));
          throw DBusMalformedInputError{std::format("Incoming DBus message is missing the required '{}' header field",
                                                    magic_enum::enum_name(field.decimalCode))};
        }
      }

      // Specific check for SIGNATURE, it is non-optional if the message body has a non-zero length
      if (messageLength != 0 && headerFields[static_cast<uint8_t>(HeaderFieldCode::SIGNATURE) - 1].index() == 0)
      {
        LOG_ERROR(LOGGER, "Incoming DBus message did not specify a Signature while providing a non-zero body");
        throw DBusMalformedInputError{
            "Incoming DBus message did not specify a signature while providing a non-zero body."};
      }

      return {
          .serial = serial,
          .replySerial = GetFromVariant<uint32_t>(headerFields[static_cast<uint8_t>(HeaderFieldCode::REPLY_SERIAL) - 1],
                                                  std::numeric_limits<uint32_t>::max()),
          .messageType = messageType,
          .objectPath = GetFromVariant<ObjectPathView>(headerFields[static_cast<uint8_t>(HeaderFieldCode::PATH) - 1],
                                                       ObjectPathView{""}),
          .interface = GetFromVariant<DBusInterfaceNameView>(
              headerFields[static_cast<uint8_t>(HeaderFieldCode::INTERFACE) - 1], DBusInterfaceNameView{""}),
          .member =
              GetFromVariant<std::string_view>(headerFields[static_cast<uint8_t>(HeaderFieldCode::MEMBER) - 1], ""),
          .errorName =
              GetFromVariant<std::string_view>(headerFields[static_cast<uint8_t>(HeaderFieldCode::ERROR_NAME) - 1], ""),
          .signature = GetFromVariant<SignatureView>(headerFields[static_cast<uint8_t>(HeaderFieldCode::SIGNATURE) - 1],
                                                     SignatureView{""}),
          .sender =
              GetFromVariant<std::string_view>(headerFields[static_cast<uint8_t>(HeaderFieldCode::SENDER) - 1], ""),
          .destination = GetFromVariant<std::string_view>(
              headerFields[static_cast<uint8_t>(HeaderFieldCode::DESTINATION) - 1], ""),
          .messageLength = messageLength,
          .headerFieldLength = headerFieldLength,
          .nrOfUnixFDs =
              GetFromVariant<uint32_t>(headerFields[static_cast<uint8_t>(HeaderFieldCode::UNIX_FDS) - 1], 0)};
    }
  }  // namespace

  DBusMessageHeader::DBusMessageHeader(std::span<byte const> data, uint32_t serial, DBusMessageType messageType,
                                       uint32_t headerFieldLength, uint32_t messageLength)
    : m_data(UnmarshalDBusHeader(data, serial, messageType, headerFieldLength, messageLength))
  {
  }

  uint32_t DBusMessageHeader::GetSerial() const
  {
    return m_data.serial;
  }

  uint32_t DBusMessageHeader::GetReplySerial() const
  {
    return m_data.replySerial;
  }

  DBusMessageType DBusMessageHeader::GetMessageType() const
  {
    return m_data.messageType;
  }

  uint32_t DBusMessageHeader::GetHeaderFieldsLength() const
  {
    return m_data.headerFieldLength;
  }

  uint32_t DBusMessageHeader::GetMessageLength() const
  {
    return m_data.messageLength;
  }

  Signature DBusMessageHeader::GetSignature() const
  {
    return Signature{m_data.signature};
  }

  ObjectPath DBusMessageHeader::GetObjectPath() const
  {
    return ObjectPath{m_data.objectPath};
  }

  DBusInterfaceName DBusMessageHeader::GetInterface() const
  {
    return DBusInterfaceName{m_data.interface};
  }

  std::string_view DBusMessageHeader::GetMember() const
  {
    return m_data.member;
  }

  std::string_view DBusMessageHeader::GetSender() const
  {
    return m_data.sender;
  }

  std::string_view DBusMessageHeader::GetDestination() const
  {
    return m_data.destination;
  }

  std::string_view DBusMessageHeader::GetErrorName() const
  {
    return m_data.errorName;
  }

  uint32_t DBusMessageHeader::GetNrOfUnixFDs() const
  {
    return m_data.nrOfUnixFDs;
  }

  IncomingDBusMessage::IncomingDBusMessage(DBusMessageHeader header, MessageBuffer fullMessage, uint32_t bodyOffset,
                                           std::vector<UnixFD>&& unixFDs /* = {} */)
    : m_fullMessage(std::move(fullMessage))
    , m_header(std::move(header))
    , m_bodyOffset(bodyOffset)
    , m_unixFDs(std::move(unixFDs))
  {
  }

  IncomingDBusMessage::IncomingDBusMessage(IncomingDBusMessage&& other) noexcept
    : m_fullMessage(std::move(other.m_fullMessage))
    , m_header(std::move(other.m_header))
    , m_bodyOffset(other.m_bodyOffset)
    , m_unixFDs(std::move(other.m_unixFDs))
  {
  }

  IncomingDBusMessage& IncomingDBusMessage::operator=(IncomingDBusMessage&& other) noexcept
  {
    m_fullMessage = std::move(other.m_fullMessage);
    m_header = std::move(other.m_header);
    m_bodyOffset = other.m_bodyOffset;
    m_unixFDs = std::move(other.m_unixFDs);

    return *this;
  }

  IncomingDBusMessage IncomingDBusMessage::DeepCopy() const
  {
    uint32_t capacity{};  // we don't really care about this
    MessageBuffer fullMessage{AllocateMessageBuffer(m_bodyOffset + m_header.GetMessageLength(), capacity)};
    std::memcpy(fullMessage.get(), m_fullMessage.get(), m_bodyOffset + m_header.GetMessageLength());
    std::vector<UnixFD> unixFDs{m_unixFDs};

    return IncomingDBusMessage{
        DBusMessageHeader{std::span<byte const>{fullMessage.get(), fullMessage.get() + FIRST_HEADER_PART_SIZE +
                                                                       m_header.m_data.headerFieldLength},
                          m_header.m_data.serial, m_header.m_data.messageType, m_header.m_data.headerFieldLength,
                          m_header.m_data.messageLength},
        std::move(fullMessage), m_bodyOffset, std::move(unixFDs)};
  }

  std::string_view IncomingDBusMessage::GetMember() const
  {
    return m_header.GetMember();
  }

  uint32_t IncomingDBusMessage::GetSerial() const
  {
    return m_header.GetSerial();
  }

  std::string_view IncomingDBusMessage::GetSender() const
  {
    return m_header.GetSender();
  }

  DBusMessageHeader const& IncomingDBusMessage::GetHeader() const
  {
    return m_header;
  }

  Signature IncomingDBusMessage::GetSignature() const
  {
    return m_header.GetSignature();
  }

  bool IncomingDBusMessage::HasArguments() const
  {
    return m_header.GetMessageLength() > 0;
  }

  MessageBuffer const& IncomingDBusMessage::GetRawData() const
  {
    return m_fullMessage;
  }

  std::span<byte const> IncomingDBusMessage::GetMessageBody() const
  {
    return std::span<byte const>{m_fullMessage.get() + m_bodyOffset, m_header.GetMessageLength()};
  }

  std::string IncomingDBusMessage::GetInfo() const
  {
    std::string info{std::format(
        "IncomingDBusMessage Info: Message Type: {}, Method: {}, Path: {}, Interface: {}, Destination: {}, Signature: "
        "{}, Error Name: {}, Reply Serial: {}",
        magic_enum::enum_name(m_header.GetMessageType()), !m_header.GetMember().empty() ? m_header.GetMember() : "N/A",
        !m_header.m_data.objectPath.empty() ? m_header.GetObjectPath().GetPath() : "N/A",
        !m_header.m_data.interface.empty() ? m_header.GetInterface().GetName() : "N/A",
        !m_header.GetDestination().empty() ? m_header.GetDestination() : "N/A",
        !m_header.GetSignature().empty() ? m_header.GetSignature().GetSignature() : "N/A",
        !m_header.GetErrorName().empty() ? m_header.GetErrorName() : "N/A",
        m_header.GetReplySerial() != std::numeric_limits<uint32_t>::max() ? std::to_string(m_header.GetReplySerial())
                                                                          : "N/A")};

    return info;
  }
}  // namespace cxxbus

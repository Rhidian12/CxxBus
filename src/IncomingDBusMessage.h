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

#include <cstdint>
#include <optional>

#include "DBus.h"
#include "DBusTypes.h"
#include "MessageBuffer.h"

namespace cxxbus
{
  class DBusMessageHeader
  {
   public:
    struct ReplyData
    {
      uint32_t serial;
      std::optional<uint32_t> replySerial;
      DBusMessageType messageType;
      std::optional<ObjectPath> objectPath;
      std::optional<DBusInterfaceName> interface;
      std::optional<std::string> member;
      std::optional<std::string> errorName;
      std::optional<Signature> signature;
      std::optional<std::string> sender;
      std::optional<std::string> destination;
      uint32_t messageLength;
      uint32_t headerFieldLength;

      bool operator==(ReplyData const&) const noexcept = default;
    };

   private:
    std::unique_ptr<ReplyData> m_data;

   public:
    DBusMessageHeader() = default;
    DBusMessageHeader(std::span<byte const> data, uint32_t serial, DBusMessageType messageType,
                      uint32_t headerFieldLength, uint32_t messageLength);

    DBusMessageHeader(DBusMessageHeader const&) = delete;
    DBusMessageHeader& operator=(DBusMessageHeader const&) = delete;
    DBusMessageHeader(DBusMessageHeader&& other) = default;
    DBusMessageHeader& operator=(DBusMessageHeader&& other) = default;

    DBusMessageHeader DeepCopy() const;

    uint32_t GetSerial() const;
    std::optional<uint32_t> const& GetReplySerial() const;
    DBusMessageType GetMessageType() const;
    uint32_t GetHeaderFieldsLength() const;
    uint32_t GetMessageLength() const;
    std::optional<Signature> const& GetSignature() const;
    std::optional<ObjectPath> const& GetObjectPath() const;
    std::optional<DBusInterfaceName> const& GetInterface() const;
    // Either method name or signal name, depending on message type
    std::optional<std::string> const& GetMember() const;
    std::optional<std::string> const& GetSender() const;
    std::optional<std::string> const& GetDestination() const;
    std::optional<std::string> const& GetErrorName() const;

    bool operator==(DBusMessageHeader const&) const noexcept = default;
  };

  class IncomingDBusMessage
  {
   private:
    MessageBuffer m_fullMessage;
    DBusMessageHeader m_header;
    uint32_t m_bodyOffset;

   public:
    IncomingDBusMessage(DBusMessageHeader header, MessageBuffer fullMessage, uint32_t bodyOffset);
    IncomingDBusMessage() = default;

    IncomingDBusMessage(IncomingDBusMessage const&) noexcept = delete;
    IncomingDBusMessage& operator=(IncomingDBusMessage const&) noexcept = delete;
    IncomingDBusMessage(IncomingDBusMessage&& other) noexcept;
    IncomingDBusMessage& operator=(IncomingDBusMessage&& other) noexcept;

    IncomingDBusMessage DeepCopy() const;

    std::optional<std::string> const& GetMember() const;
    uint32_t GetSerial() const;
    std::optional<std::string> const& GetSender() const;
    DBusMessageHeader const& GetHeader() const;
    std::optional<Signature> const& GetSignature() const;

    template <IsDBusType T>
    T Get() const
    {
      return UnmarshalDBusType<T>(GetMessageBody(), m_header.GetSignature()->GetSignature());
    }

    // Do we have any arguments in our message body?
    // i.e. is the message body empty or not?
    bool HasArguments() const;

    // Only useful for debugging purposes
    MessageBuffer const& GetRawData() const;

    std::span<byte const> GetMessageBody() const;

    std::string GetInfo() const;

    bool operator==(IncomingDBusMessage const&) const noexcept = default;
  };
}  // namespace cxxbus

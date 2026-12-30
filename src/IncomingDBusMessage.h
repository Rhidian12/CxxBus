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

#include "DBus.h"
#include "DBusConcepts.h"
#include "DBusTypes.h"
#include "MessageBuffer.h"

namespace cxxbus
{
  class DBusMessageHeader
  {
   private:
    friend class IncomingDBusMessage;

   public:
    struct ReplyData
    {
      uint32_t serial;
      uint32_t replySerial;
      DBusMessageType messageType;
      ObjectPathView objectPath;
      DBusInterfaceNameView interface;
      std::string_view member;
      std::string_view errorName;
      SignatureView signature;
      std::string_view sender;
      std::string_view destination;
      uint32_t messageLength;
      uint32_t headerFieldLength;
      uint32_t nrOfUnixFDs;

      bool operator==(ReplyData const&) const noexcept = default;
    };

   private:
    ReplyData m_data;

   public:
    DBusMessageHeader() = default;
    DBusMessageHeader(std::span<byte const> data, uint32_t serial, DBusMessageType messageType,
                      uint32_t headerFieldLength, uint32_t messageLength);

    uint32_t GetSerial() const;
    uint32_t GetReplySerial() const;
    DBusMessageType GetMessageType() const;
    uint32_t GetHeaderFieldsLength() const;
    uint32_t GetMessageLength() const;
    Signature GetSignature() const;
    ObjectPath GetObjectPath() const;
    DBusInterfaceName GetInterface() const;
    // Either method name or signal name, depending on message type
    std::string_view GetMember() const;
    std::string_view GetSender() const;
    std::string_view GetDestination() const;
    std::string_view GetErrorName() const;
    uint32_t GetNrOfUnixFDs() const;

    bool operator==(DBusMessageHeader const&) const noexcept = default;
  };

  class IncomingDBusMessage
  {
   private:
    MessageBuffer m_fullMessage;
    DBusMessageHeader m_header;
    uint32_t m_bodyOffset;
    std::vector<UnixFD> m_unixFDs;

   public:
    IncomingDBusMessage(DBusMessageHeader header, MessageBuffer fullMessage, uint32_t bodyOffset,
                        std::vector<UnixFD>&& unixFDs = {});
    IncomingDBusMessage() = default;  // Must be default constructible for Boost.Asio channels

    IncomingDBusMessage(IncomingDBusMessage const&) noexcept = delete;
    IncomingDBusMessage& operator=(IncomingDBusMessage const&) noexcept = delete;
    IncomingDBusMessage(IncomingDBusMessage&& other) noexcept;
    IncomingDBusMessage& operator=(IncomingDBusMessage&& other) noexcept;

    IncomingDBusMessage DeepCopy() const;

    std::string_view GetMember() const;
    uint32_t GetSerial() const;
    std::string_view GetSender() const;
    DBusMessageHeader const& GetHeader() const;
    Signature GetSignature() const;

    template <IsDBusType T>
    T Get() const
    {
      // TODO: Just like in 'DBusMessage' this doesn't really make sense
      // This does not take any container type into account
      // Do I pass an array of Unix FDs everywhere?
      // I think that might be the easiest, especially if I default the argument everywhere so I don't have to change
      // all the callsites but how would I get the data out of it then? References can't have default arguments.
      // Changing the return type means changing all call sites ... Maybe I just bite the bullet? I don't see a way
      // around it tbh and 'UnmarshalDBusType' is not meant to be public API anyway
      if constexpr (IsDBusUnixFD<std::decay_t<T>>)
      {
        return m_unixFDs.front();
      }

      return UnmarshalDBusType<T>(GetMessageBody(), m_header.GetSignature().GetSignature());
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

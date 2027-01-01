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

#include "DBusTypes.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <string>

#include "DBusHelpers.h"
#include "Log.h"

namespace cxxbus
{
  namespace
  {
    constexpr uint8_t MAX_DBUS_NAME_LENGTH = 255;

    // Returns std::nullopt if the provided name is valid
    // Returns a filled std::optional containing an error reason if the name is invalid
    std::optional<std::string> ValidateDBusName(std::string const& name, bool validateWellKnownName)
    {
      // A well-known name must be:
      //  - Non-empty
      //  - Not start with ':'
      //  - Not start with '.'
      //  - Composed of one or more elements separated by a '.'. All elements must be non-empty
      //  - Names must contain at least one '.' (and thus at least 2 elements)
      //  - Not be longer than 255

      std::string const prefix{validateWellKnownName ? "Well-known" : "Unique connection"};

      if (name.empty()) return std::format("{} name cannot be empty", prefix);
      if (validateWellKnownName && name[0] == ':') return "Well-known name cannot start with ':'";
      if (!validateWellKnownName && name[0] != ':') return "Unique connection name must start with ':'";
      if (name[0] == '.') return std::format("{} name cannot start with '.'", prefix);
      if (std::count(name.begin(), name.end(), '.') == 0) return std::format("{} must contain at least 1 '.'", prefix);
      if (name.size() >= MAX_DBUS_NAME_LENGTH)
        return std::format("{} name must be shorter than 255 characters", prefix);

      return std::nullopt;
    }

    // Returns std::nullopt if the provided name is valid
    // Returns a filled std::optional containing an error reason if the name is invalid
    std::optional<std::string> ValidateDBusInterfaceName(std::string_view name)
    {
      // An interface name must be:
      //  - Non-empty
      //  - Composed of one or more elements seperated by a '.'. All elements must be non-empty
      //  - Names must contain at least one '.' (and thus at least 2 elements)
      //  - Not be longer than 255

      if (name.empty()) return "Interface name cannot be empty";
      if (std::count(name.begin(), name.end(), '.') == 0) return "Interface name must contain at least 1 '.'";
      if (name.size() >= MAX_DBUS_NAME_LENGTH) return "Interface name must be shorter than 255 characters";

      return std::nullopt;
    }

    // Returns std::nullopt if the provided path is valid
    // Returns a filled std::optional containing an error reason if the path is invalid
    std::optional<std::string> ValidateDBusObjectPath(std::string_view path)
    {
      // An Object Path must be:
      //  - Non-empty
      //  - Start with '/'
      //  - Each element must only contain the ASCII characters '[A-Z][a-z][0-9]_'
      //  - No element can be empty
      //  - Multiple '/' cannot appear in sequence
      //  - A trailing '/' is not allowed unless the path is the root path ('/')

      if (path.empty()) return "Object Path cannot be empty";
      if (path[0] != '/') return "Object Path must start with '/'";
      if (path.size() == 1) return std::nullopt;  // root path

      size_t elementStart = 1;
      for (size_t i{elementStart}; i <= path.size(); ++i)
      {
        // Did we find a slash or have we reached the end of our string?
        if (i == path.size() || path[i] == '/')
        {
          // Did we already set the start of our element to this index? If so the previous index was ALSO a slash
          // Which can mean we failed for several reasons, list them and error
          if (i == elementStart)
          {
            return "Object path cannot contain empty elements in between '/', consecutive '/' or a trailing '/'";
          }

          elementStart = i + 1;
        }
        else
        {
          unsigned char const c = static_cast<unsigned char>(path[i]);
          bool const valid = ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');

          if (!valid)
          {
            return "Object Path elements can only contain characters in the following range: '[A-Z][a-z][0-9]_'";
          }
        }
      }

      return std::nullopt;
    }
  }  // namespace

  UnixFD::UnixFD(int32_t fd)
    : m_fd(fd)
  {
  }

  UnixFD::operator int32_t() const noexcept
  {
    return m_fd;
  }

  UnixFD UnixFD::Duplicate() const
  {
    int32_t fd = ::dup(m_fd);
    if (fd == -1)
    {
      LOG_ERROR(LOGGER, "The Unix FD could not be duplicated: {}", ::strerror(errno));
      throw std::runtime_error{std::format("The Unix FD could not be duplicated: {}", ::strerror(errno))};
    }

    return UnixFD{fd};
  }

  bool UnixFD::operator==(int32_t const other) const noexcept
  {
    return m_fd == other;
  }

  ObjectPath::ObjectPath(std::string path)
    : m_path()
  {
    if (auto ret{ValidateDBusObjectPath(path)}; ret.has_value())
    {
      throw InvalidDBusObjectPath{ret.value()};
    }

    m_path = std::move(path);
  }

  ObjectPath::ObjectPath(char const* path)
    : ObjectPath{std::string{path}}
  {
  }

  ObjectPath::ObjectPath(char const* path, size_t length)
    : ObjectPath{std::string{path, length}}
  {
  }

  uint32_t ObjectPath::size() const
  {
    return m_path.size();
  }

  ObjectPath::operator std::string() const
  {
    return m_path;
  }

  ObjectPath::operator std::string_view() const
  {
    return m_path;
  }

  ObjectPath::operator ObjectPathView() const
  {
    return ObjectPathView{m_path};
  }

  std::string const& ObjectPath::GetPath() const
  {
    return m_path;
  }

  char const* ObjectPath::data() const
  {
    return m_path.data();
  }

  bool ObjectPath::contains(char c) const
  {
    return m_path.contains(c);
  }

  bool ObjectPath::operator==(std::string const& str) const noexcept
  {
    return m_path == str;
  }

  ObjectPathView::ObjectPathView(std::string_view path)
    : m_path(path)
  {
  }

  ObjectPathView::ObjectPathView(char const* path)
    : ObjectPathView{std::string_view{path}}
  {
  }

  ObjectPathView::ObjectPathView(char const* path, size_t length)
    : ObjectPathView{std::string_view{path, length}}
  {
  }

  uint32_t ObjectPathView::size() const
  {
    return m_path.size();
  }

  ObjectPathView::operator std::string() const
  {
    return std::string{m_path};
  }

  ObjectPathView::operator std::string_view() const
  {
    return m_path;
  }

  ObjectPathView::operator ObjectPath() const
  {
    return ObjectPath{std::string{m_path}};
  }

  std::string_view ObjectPathView::GetPath() const
  {
    return m_path;
  }

  char const* ObjectPathView::data() const
  {
    return m_path.data();
  }

  bool ObjectPathView::contains(char c) const
  {
    return m_path.contains(c);
  }

  bool ObjectPathView::empty() const
  {
    return m_path.empty();
  }

  bool ObjectPathView::operator==(std::string const& str) const noexcept
  {
    return m_path == str;
  }

  bool ObjectPathView::operator==(std::string_view str) const noexcept
  {
    return m_path == str;
  }

  Signature::Signature(std::string signature)
    : m_signature(std::move(signature))
  {
  }

  Signature::Signature(char const* signature)
    : Signature(std::string{signature})
  {
  }

  Signature::Signature(char const* signature, size_t length)
    : Signature(std::string{signature, length})
  {
  }

  Signature::Signature(std::string_view signature)
    : Signature(std::string{signature})
  {
  }

  uint32_t Signature::size() const
  {
    return m_signature.size();
  }

  Signature::operator std::string() const
  {
    return m_signature;
  }

  Signature::operator std::string_view() const
  {
    return m_signature;
  }

  Signature::operator SignatureView() const
  {
    return SignatureView{m_signature};
  }

  std::string const& Signature::GetSignature() const
  {
    return m_signature;
  }

  // Get the alignment of the contained signature
  uint8_t Signature::GetAlignmentOfSignature() const
  {
    return ::cxxbus::GetAlignmentOfSignature(m_signature[0]);
  }

  bool Signature::empty() const
  {
    return m_signature.empty();
  }

  char const* Signature::data() const
  {
    return m_signature.data();
  }

  bool Signature::contains(char c) const
  {
    return m_signature.contains(c);
  }

  bool Signature::operator==(std::string const& str) const
  {
    return m_signature == str;
  }

  SignatureView::SignatureView(char const* signature)
    : m_signature(signature)
  {
  }

  SignatureView::SignatureView(char const* signature, size_t length)
    : m_signature(signature, length)
  {
  }

  SignatureView::SignatureView(std::string_view signature)
    : m_signature(signature)
  {
  }

  uint32_t SignatureView::size() const
  {
    return m_signature.size();
  }

  SignatureView::operator std::string() const
  {
    return std::string{m_signature};
  }

  SignatureView::operator std::string_view() const
  {
    return m_signature;
  }

  SignatureView::operator Signature() const
  {
    return Signature{std::string{m_signature}};
  }

  std::string_view SignatureView::GetSignature() const
  {
    return m_signature;
  }

  // Get the alignment of the contained signature
  uint8_t SignatureView::GetAlignmentOfSignature() const
  {
    return ::cxxbus::GetAlignmentOfSignature(m_signature[0]);
  }

  bool SignatureView::empty() const
  {
    return m_signature.empty();
  }

  char const* SignatureView::data() const
  {
    return m_signature.data();
  }

  bool SignatureView::contains(char c) const
  {
    return m_signature.contains(c);
  }

  bool SignatureView::operator==(std::string const& str) const
  {
    return m_signature == str;
  }

  bool SignatureView::operator==(std::string_view str) const
  {
    return m_signature == str;
  }

  bool ObjectPath::empty() const
  {
    return m_path.empty();
  }

  DBusUniqueConnectionName::DBusUniqueConnectionName(std::string uniqueConnectionName)
    : m_name()
  {
    if (auto result{ValidateDBusName(uniqueConnectionName, false)}; result.has_value())
    {
      throw InvalidDBusName{result.value()};
    }

    m_name = std::move(uniqueConnectionName);
  }

  std::string const& DBusUniqueConnectionName::GetName() const
  {
    return m_name;
  }

  uint32_t DBusUniqueConnectionName::size() const
  {
    return m_name.size();
  }

  bool DBusUniqueConnectionName::empty() const
  {
    return m_name.empty();
  }

  DBusUniqueConnectionName::operator std::string() const
  {
    return m_name;
  }

  char const* DBusUniqueConnectionName::data() const
  {
    return m_name.data();
  }

  bool DBusUniqueConnectionName::contains(char c) const
  {
    return m_name.contains(c);
  }

  DBusWellKnownName::DBusWellKnownName(std::string wellKnownName)
    : m_name()
  {
    if (auto result{ValidateDBusName(wellKnownName, true)}; result.has_value())
    {
      throw InvalidDBusName{result.value()};
    }

    m_name = std::move(wellKnownName);
  }

  std::string const& DBusWellKnownName::GetName() const
  {
    return m_name;
  }

  uint32_t DBusWellKnownName::size() const
  {
    return m_name.size();
  }

  bool DBusWellKnownName::empty() const
  {
    return m_name.empty();
  }

  DBusWellKnownName::operator std::string() const
  {
    return m_name;
  }

  char const* DBusWellKnownName::data() const
  {
    return m_name.data();
  }

  bool DBusWellKnownName::contains(char c) const
  {
    return m_name.contains(c);
  }

  bool DBusWellKnownName::operator==(std::string const& str) const noexcept
  {
    return m_name == str;
  }

  DBusInterfaceName::DBusInterfaceName(std::string interfaceName)
    : m_name()
  {
    if (auto result{ValidateDBusInterfaceName(interfaceName)}; result.has_value())
    {
      throw InvalidDBusName{result.value()};
    }

    m_name = std::move(interfaceName);
  }

  DBusInterfaceName::DBusInterfaceName(char const* interfaceName)
    : DBusInterfaceName(std::string{interfaceName})
  {
  }

  DBusInterfaceName::DBusInterfaceName(char const* interfaceName, size_t length)
    : DBusInterfaceName(std::string{interfaceName, length})
  {
  }

  std::string const& DBusInterfaceName::GetName() const
  {
    return m_name;
  }

  uint32_t DBusInterfaceName::size() const
  {
    return m_name.size();
  }

  bool DBusInterfaceName::empty() const
  {
    return m_name.empty();
  }

  char const* DBusInterfaceName::data() const
  {
    return m_name.data();
  }

  bool DBusInterfaceName::contains(char c) const
  {
    return m_name.contains(c);
  }

  DBusInterfaceName::operator std::string() const
  {
    return m_name;
  }

  DBusInterfaceName::operator std::string_view() const
  {
    return m_name;
  }

  DBusInterfaceName::operator DBusInterfaceNameView() const
  {
    return DBusInterfaceNameView{m_name};
  }

  bool DBusInterfaceName::operator==(std::string const& str) const
  {
    return m_name == str;
  }

  DBusInterfaceNameView::DBusInterfaceNameView(std::string_view interfaceName)
    : m_name(std::move(interfaceName))
  {
  }

  DBusInterfaceNameView::DBusInterfaceNameView(char const* interfaceName)
    : DBusInterfaceNameView(std::string_view{interfaceName})
  {
  }

  DBusInterfaceNameView::DBusInterfaceNameView(char const* interfaceName, size_t length)
    : DBusInterfaceNameView(std::string_view{interfaceName, length})
  {
  }

  std::string_view DBusInterfaceNameView::GetName() const
  {
    return m_name;
  }

  uint32_t DBusInterfaceNameView::size() const
  {
    return m_name.size();
  }

  bool DBusInterfaceNameView::empty() const
  {
    return m_name.empty();
  }

  char const* DBusInterfaceNameView::data() const
  {
    return m_name.data();
  }

  bool DBusInterfaceNameView::contains(char c) const
  {
    return m_name.contains(c);
  }

  DBusInterfaceNameView::operator std::string() const
  {
    return std::string{m_name};
  }

  DBusInterfaceNameView::operator std::string_view() const
  {
    return m_name;
  }

  DBusInterfaceNameView::operator DBusInterfaceName() const
  {
    return DBusInterfaceName{std::string{m_name}};
  }

  bool DBusInterfaceNameView::operator==(std::string const& str) const
  {
    return m_name == str;
  }

  bool DBusInterfaceNameView::operator==(std::string_view str) const
  {
    return m_name == str;
  }

  DBusErrorName::DBusErrorName(std::string const& errorName)
    : m_name()
  {
    if (auto result{ValidateDBusInterfaceName(errorName)}; result.has_value())
    {
      throw InvalidDBusName{result.value()};
    }

    m_name = std::move(errorName);
  }

  std::string const& DBusErrorName::GetName() const
  {
    return m_name;
  }

  uint32_t DBusErrorName::size() const
  {
    return m_name.size();
  }

  DBusErrorName::operator std::string() const
  {
    return m_name;
  }

  bool DBusErrorName::empty() const
  {
    return m_name.empty();
  }

  char const* DBusErrorName::data() const
  {
    return m_name.data();
  }

  bool DBusErrorName::contains(char c) const
  {
    return m_name.contains(c);
  }

  bool DBusErrorName::operator==(std::string const& str) const
  {
    return m_name == str;
  }
}  // namespace cxxbus

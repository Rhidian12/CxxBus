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

#include "DBus.h"

namespace cxxbus
{
  template class MultipleCompleteTypes<std::string>;
  template class MultipleCompleteTypes<std::string, std::string>;
  template class MultipleCompleteTypes<std::string, std::string, Variant>;
  template class MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t>;

  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<bool>(bool const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint8_t>(uint8_t const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint16_t>(uint16_t const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<int16_t>(int16_t const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint32_t>(uint32_t const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<int32_t>(int32_t const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<uint64_t>(uint64_t const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<int64_t>(int64_t const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<float>(float const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<double>(double const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::string>(std::string const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::string_view>(std::string_view const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<char const*>(char const* const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<Variant>(Variant const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<Signature>(Signature const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<ObjectPath>(ObjectPath const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<DBusInterfaceName>(
      DBusInterfaceName const&);

  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<bool>>(
      std::vector<bool> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint8_t>>(
      std::vector<uint8_t> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint16_t>>(
      std::vector<uint16_t> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<int16_t>>(
      std::vector<int16_t> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint32_t>>(
      std::vector<uint32_t> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<int32_t>>(
      std::vector<int32_t> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<uint64_t>>(
      std::vector<uint64_t> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<int64_t>>(
      std::vector<int64_t> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<float>>(
      std::vector<float> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<double>>(
      std::vector<double> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<std::string>>(
      std::vector<std::string> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<std::string_view>>(
      std::vector<std::string_view> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<char const*>>(
      std::vector<char const*> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<Variant>>(
      std::vector<Variant> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<Signature>>(
      std::vector<Signature> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<ObjectPath>>(
      std::vector<ObjectPath> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::vector<DBusInterfaceName>>(
      std::vector<DBusInterfaceName> const&);

  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::map<std::string, std::string>>(
      std::map<std::string, std::string> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<std::map<std::string, Variant>>(
      std::map<std::string, Variant> const&);

  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<MultipleCompleteTypes<std::string>>(
      MultipleCompleteTypes<std::string> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>> MarshalDBusType<
      MultipleCompleteTypes<std::string, std::string>>(MultipleCompleteTypes<std::string, std::string> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>>
  MarshalDBusType<MultipleCompleteTypes<std::string, std::string, Variant>>(
      MultipleCompleteTypes<std::string, std::string, Variant> const&);
  template std::pair<std::vector<byte>, std::vector<UnixFD>>
  MarshalDBusType<MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t>>(
      MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t> const&);
}  // namespace cxxbus

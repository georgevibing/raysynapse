#pragma once
// Functions with which ../src/desk.ts writes option structs and reads results in the memory of a module. Include it
// after the generated header of the module, which defines the tables.

#include <emscripten/bind.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

// Replaces the demangler of the C++ runtime, which adds 45 kB to each module. ../src only searches the type name of an
// exception for substrings, which the mangled name contains too.
extern "C" char* __cxa_demangle(const char*, char*, std::size_t*, int* status) {
    if (status)
        *status = -2;
    return nullptr;
}

namespace package {
using Address = std::uintptr_t; // Into the module's heap.
using Text = const std::string&;

template <class T> Address address(const T& value) { return reinterpret_cast<Address>(&value); }
template <class T> Address keep(T value) { // Valid until the next call for the same type.
    static T last;
    last = std::move(value);
    return address(last);
}

inline void bindDesk() {
    using emscripten::function;
    function("readString", +[](Address text) { return *reinterpret_cast<const std::string*>(text); });
    function("readView", +[](Address text) { return std::string(*reinterpret_cast<const std::string_view*>(text)); });
    function("writeString", +[](Address text, Text value) { *reinterpret_cast<std::string*>(text) = value; });
    function("defaultsOf", +[](unsigned index) { return reinterpret_cast<Address>(defaults(index)); });
    function("givenAt", +[](unsigned index) { return reinterpret_cast<Address>(given(index)); });
    function("givenList", +[](unsigned index) { return reinterpret_cast<Address>(givenList(index)); });
    function("clear", +[](unsigned index, Address at) { clear(index, reinterpret_cast<void*>(at)); });
    function("resize", +[](int index, Address list, unsigned count) { return reinterpret_cast<Address>(resize(index, reinterpret_cast<void*>(list), count)); });
    function("layoutTable", +[] { return address(layout); });
    function("layoutSize", +[] { return unsigned(std::size(layout)); });
}
} // namespace package

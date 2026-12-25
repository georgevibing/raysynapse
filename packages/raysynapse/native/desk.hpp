#pragma once
// What ../src/desk.ts calls to write the options of a call and to read a result. Include it after the
// generated header of the module, whose tables it hands over.

#include <emscripten/bind.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

// The C++ library turns the type of an exception into readable text with 45 kB of code. The library
// in ../src only looks for words in that name, and they are in its short form too.
extern "C" char* __cxa_demangle(const char*, char*, std::size_t*, int* status) {
    if (status)
        *status = -2;
    return nullptr;
}

namespace package {
using Address = std::uintptr_t; // Into the module's heap.
using Text = const std::string&;

template <class T> Address address(const T& value) { return reinterpret_cast<Address>(&value); }
template <class T> Address keep(T value) { // Until the next call for one of these.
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

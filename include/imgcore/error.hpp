// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
// Errors at the C boundary. A library throws ic::error (or lets std::bad_alloc escape) inside api_guard; the guard
// turns it into an ic_status and keeps the message for <lib>_last_error(). The slot is an inline function's
// thread_local: with hidden visibility (imgcore_library_defaults) each shared library has its own.
#pragma once
#include "imgcore/imgcore.h"
#include <exception>
#include <new>
#include <stdexcept>
#include <string>

namespace ic {

class error : public std::runtime_error {
  public:
    error(ic_status s, const std::string &msg) : std::runtime_error(msg), s_(s) {}
    ic_status status() const { return s_; }

  private:
    ic_status s_;
};

namespace detail {
inline std::string &error_slot()
{
    thread_local std::string s;
    return s;
}
} // namespace detail

inline const char *last_error() { return detail::error_slot().c_str(); }
inline void set_error(const char *msg) { detail::error_slot() = msg ? msg : ""; }
inline void clear_error() { detail::error_slot().clear(); }

// Throws error(IC_E_ARG, msg) when cond is false.
inline void require(bool cond, const char *msg)
{
    if (!cond) throw error(IC_E_ARG, msg);
}

template <class F> ic_status api_guard(F &&f) noexcept
{
    try {
        const ic_status s = f();
        if (s == IC_OK) clear_error();
        return s;
    } catch (const error &e) {
        set_error(e.what());
        return e.status();
    } catch (const std::bad_alloc &) {
        set_error("out of memory");
        return IC_E_NOMEM;
    } catch (const std::exception &e) {
        set_error(e.what());
        return IC_E_INTERNAL;
    } catch (...) {
        set_error("unknown exception");
        return IC_E_INTERNAL;
    }
}

} // namespace ic

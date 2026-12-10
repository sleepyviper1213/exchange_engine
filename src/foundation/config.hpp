#pragma once

// The one place that detects the compiler, platform, build mode and sanitizers,
// and spells compiler-specific attributes. Everything else asks through these
// macros and does not test __GNUC__, __linux__, NDEBUG or __has_feature itself.
//
// Detection macros are always defined, to 0 or 1:
//   #if EXCHANGE_LINUX && EXCHANGE_X86_64
// so a misspelt one is a -Wundef warning instead of a silent 0.

// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#include <version> // IWYU pragma: keep (__cpp_lib_* feature-test macros)

// ---- Probes, safe on compilers that lack them ------------------------------

#ifdef __has_include
#define EXCHANGE_HAS_INCLUDE(...) __has_include(__VA_ARGS__)
#else
#define EXCHANGE_HAS_INCLUDE(...) 0
#endif

#ifdef __has_feature
#define EXCHANGE_HAS_FEATURE(x) __has_feature(x)
#else
#define EXCHANGE_HAS_FEATURE(x) 0
#endif

// ---- Compiler --------------------------------------------------------------
// clang-cl is clang and also defines _MSC_VER; EXCHANGE_MSVC is cl.exe only.

#if defined(__clang__)
#define EXCHANGE_CLANG 1
#else
#define EXCHANGE_CLANG 0
#endif

#if defined(__GNUC__) && !defined(__clang__)
#define EXCHANGE_GCC 1
#else
#define EXCHANGE_GCC 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define EXCHANGE_MSVC 1
#else
#define EXCHANGE_MSVC 0
#endif

/// GCC or clang: understands GNU attributes, __builtin_* and __atomic_*.
#define EXCHANGE_GNU_LIKE (EXCHANGE_GCC || EXCHANGE_CLANG)

// ---- Operating system and architecture -------------------------------------

#if defined(_WIN32)
#define EXCHANGE_WINDOWS 1
#else
#define EXCHANGE_WINDOWS 0
#endif

#if defined(__linux__)
#define EXCHANGE_LINUX 1
#else
#define EXCHANGE_LINUX 0
#endif

#if defined(__APPLE__)
#define EXCHANGE_APPLE 1
#else
#define EXCHANGE_APPLE 0
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define EXCHANGE_X86_64 1
#else
#define EXCHANGE_X86_64 0
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#define EXCHANGE_AARCH64 1
#else
#define EXCHANGE_AARCH64 0
#endif

#if defined(__i386__) || defined(_M_IX86)
#define EXCHANGE_X86_32 1
#else
#define EXCHANGE_X86_32 0
#endif

// ---- Build mode ------------------------------------------------------------

#if defined(NDEBUG)
#define EXCHANGE_DEBUG 0
#else
#define EXCHANGE_DEBUG 1
#endif

// ---- Sanitizers ------------------------------------------------------------

#if defined(__SANITIZE_ADDRESS__) || EXCHANGE_HAS_FEATURE(address_sanitizer)
#define EXCHANGE_ASAN 1
#else
#define EXCHANGE_ASAN 0
#endif

#if defined(__SANITIZE_THREAD__) || EXCHANGE_HAS_FEATURE(thread_sanitizer)
#define EXCHANGE_TSAN 1
#else
#define EXCHANGE_TSAN 0
#endif

// --- lifetime diagnostics -------------------------------------------------
//
// EXCHANGE_POINTER and EXCHANGE_OWNER are a pair, and which one a type gets is
// decided by whether it keeps the callable alive. A view (function_ref) is a
// POINTER; a container (move_only_function) is an OWNER. Swapping them is
// worse than omitting both: a POINTER on an owner makes clang reject
// `move_only_function<void()> f = []{...};`, which is the normal use.
//
// The pair is what earns its keep - clang diagnoses a POINTER initialised from
// an OWNER temporary, so `function_ref<void()> r = make_move_only_function();`
// is caught at compile time. Neither attribute changes codegen or layout.
//
// This is deliberately a diagnostic rather than a constraint, and a constraint
// could not do the job: `requires is_lvalue_reference_v<F>` on the converting
// constructor rejects the *safe* case too, because both spellings hand it the
// same prvalue closure -
//
//     any_of([](int x) noexcept { ... });       // safe: lives for the call
//     function_ref<void(int)> r = [&] { ... };  // dangles at the `;`
//
// - and value category is all a constraint can see. `spsc_queue::consume_all`
// and every one of its call sites are the first form, so rejecting rvalues
// would break the idiom function_ref exists for. Clang's flow analysis does
// separate them, so `set_warnings` promotes it: -Werror=dangling, which covers
// -Wdangling and -Wreturn-stack-address. Clang-only - GCC ignores the gsl::
// attributes and has no equivalent - so the gate lives on the clang presets.
//
// C++26 draws the same line. Its converting constructor takes rvalues; the one
// that refuses them (`!is_rvalue_reference_v<U&&>`) is the nontype_t overload
// binding a *separate* object to a compile-time callable, where no
// argument-passing idiom exists and a temporary is never what was meant.

#ifdef __has_cpp_attribute
#if __has_cpp_attribute(clang::lifetimebound)
#define EXCHANGE_LIFETIMEBOUND [[clang::lifetimebound]]
#elif __has_cpp_attribute(msvc::lifetimebound)
#define EXCHANGE_LIFETIMEBOUND [[msvc::lifetimebound]]
#endif
#if __has_cpp_attribute(gsl::Pointer)
#define EXCHANGE_POINTER [[gsl::Pointer]]
#define EXCHANGE_OWNER [[gsl::Owner]]
#endif
#if __has_cpp_attribute(clang::lifetime_capture_by)
#define EXCHANGE_CAPTURED_BY(...) [[clang::lifetime_capture_by(__VA_ARGS__)]]
#endif
#if __has_cpp_attribute(clang::coro_return_type)
#define EXCHANGE_CORO_RETURN_TYPE clang::coro_return_type
#define EXCHANGE_CORO_LIFETIMEBOUND clang::coro_lifetimebound
#define EXCHANGE_CORO_WRAPPER [[clang::coro_wrapper]]
#define EXCHANGE_CORO_NO_LIFETIMEBOUND [[clang::coro_disable_lifetimebound]]
#endif
#endif

#ifndef EXCHANGE_LIFETIMEBOUND
#define EXCHANGE_LIFETIMEBOUND
#endif
#ifndef EXCHANGE_POINTER
#define EXCHANGE_POINTER
#define EXCHANGE_OWNER
#endif
#ifndef EXCHANGE_CAPTURED_BY
#define EXCHANGE_CAPTURED_BY(...)
#endif
#ifndef EXCHANGE_CORO_RETURN_TYPE
#define EXCHANGE_CORO_RETURN_TYPE maybe_unused
#define EXCHANGE_CORO_LIFETIMEBOUND maybe_unused
#define EXCHANGE_CORO_WRAPPER
#define EXCHANGE_CORO_NO_LIFETIMEBOUND
#endif

// --- deleted-function reasons ---------------------------------------------
//
// C++26 lets `= delete("why")` carry the explanation into the diagnostic, which
// is worth having on the deletions here: what a caller does about `use of
// deleted function operator=` is not obvious, and the reason is a lifetime rule
// rather than a typo.
//
// Guarded on the language version as well as the feature macro because Clang
// defines __cpp_deleted_function under -std=c++23, where the syntax is still an
// extension - and -Wc++26-extensions plus WARNINGS_AS_ERRORS would fail the
// build. GCC sets neither until -std=c++2c. Both report __cplusplus 202400
// there, against 202302 for C++23.

#if defined(__cpp_deleted_function) && __cplusplus > 202'302L
#define EXCHANGE_DELETE(reason) = delete (reason)
#else
#define EXCHANGE_DELETE(reason) = delete
#endif

// --- codegen hints --------------------------------------------------------

#ifdef __has_cpp_attribute
#if __has_cpp_attribute(gnu::hot)
#define EXCHANGE_HOT [[gnu::hot]]
#endif
#if __has_cpp_attribute(gnu::flatten)
#define EXCHANGE_FLATTEN [[gnu::flatten]]
#elif __has_cpp_attribute(msvc::forceinline_calls)
#define EXCHANGE_FLATTEN [[msvc::forceinline_calls]]
#endif
#endif

#ifndef EXCHANGE_HOT
#define EXCHANGE_HOT
#endif
#ifndef EXCHANGE_FLATTEN
#define EXCHANGE_FLATTEN
#endif

// Not probed with __has_cpp_attribute: MSVC rejects `gnu::const` there, because
// const is a keyword and not an identifier. GCC and clang all have the three.
#if EXCHANGE_GNU_LIKE
#define EXCHANGE_COLD [[gnu::cold]]
#define EXCHANGE_PURE [[gnu::pure]]
#define EXCHANGE_CONST [[gnu::const]]
#endif

#ifndef EXCHANGE_COLD
#define EXCHANGE_COLD
#endif
#ifndef EXCHANGE_PURE
#define EXCHANGE_PURE
#endif
#ifndef EXCHANGE_CONST
#define EXCHANGE_CONST
#endif

// --- one list for every attribute that leads a declaration ------------------
//
//   EXCHANGE_ATTR(hot, flatten, nodiscard("the count says what was moved"))
//   std::size_t try_dequeue_range(...);
//
// Names: nodiscard("reason"), deprecated("reason"), noreturn, hot, cold, pure,
// const, flatten. The ones that should say why are written as calls, so a bare
// nodiscard or deprecated is left unexpanded and fails to compile; write
// [[nodiscard]] when no reason is due. An attribute the compiler lacks expands
// to nothing, as the single-attribute macros above do.

#define EXCHANGE_PP_PARENS ()
#define EXCHANGE_PP_EXPAND(...)                                                \
	EXCHANGE_PP_EXPAND4_(EXCHANGE_PP_EXPAND4_(__VA_ARGS__))
#define EXCHANGE_PP_EXPAND4_(...)                                              \
	EXCHANGE_PP_EXPAND3_(EXCHANGE_PP_EXPAND3_(__VA_ARGS__))
#define EXCHANGE_PP_EXPAND3_(...)                                              \
	EXCHANGE_PP_EXPAND2_(EXCHANGE_PP_EXPAND2_(__VA_ARGS__))
#define EXCHANGE_PP_EXPAND2_(...)                                              \
	EXCHANGE_PP_EXPAND1_(EXCHANGE_PP_EXPAND1_(__VA_ARGS__))
#define EXCHANGE_PP_EXPAND1_(...) __VA_ARGS__

#define EXCHANGE_PP_FOR_EACH(macro, ...)                                       \
	__VA_OPT__(EXCHANGE_PP_EXPAND(EXCHANGE_PP_FOR_EACH_(macro, __VA_ARGS__)))
#define EXCHANGE_PP_FOR_EACH_(macro, first, ...)                               \
	macro(first) __VA_OPT__(                                                   \
		EXCHANGE_PP_FOR_EACH_AGAIN_ EXCHANGE_PP_PARENS(macro, __VA_ARGS__))
#define EXCHANGE_PP_FOR_EACH_AGAIN_() EXCHANGE_PP_FOR_EACH_

#define EXCHANGE_ATTR(...)                                                     \
	EXCHANGE_PP_FOR_EACH(EXCHANGE_ATTR_ITEM_, __VA_ARGS__)
#define EXCHANGE_ATTR_ITEM_(item) EXCHANGE_ATTR_CASE_##item
#define EXCHANGE_ATTR_CASE_nodiscard(...) [[nodiscard(__VA_ARGS__)]]
#define EXCHANGE_ATTR_CASE_deprecated(...) [[deprecated(__VA_ARGS__)]]
#define EXCHANGE_ATTR_CASE_noreturn [[noreturn]]
#define EXCHANGE_ATTR_CASE_hot EXCHANGE_HOT
#define EXCHANGE_ATTR_CASE_cold EXCHANGE_COLD
#define EXCHANGE_ATTR_CASE_pure EXCHANGE_PURE
#define EXCHANGE_ATTR_CASE_const EXCHANGE_CONST
#define EXCHANGE_ATTR_CASE_flatten EXCHANGE_FLATTEN

// --- layout ---------------------------------------------------------------
//
// MSVC parses [[no_unique_address]] and then ignores it - honouring it would
// have broken its ABI - so the empty member it is applied to keeps occupying a
// byte plus the padding that follows. The spelling MSVC does honour is
// [[msvc::no_unique_address]], hence the order below: the vendor form wins
// where it exists, and everything else takes the standard one.
//
// Measured on an `empty e; long long x;` pair: 16 bytes under the MSVC target
// with the standard attribute against 8 with the vendor one, and 8 under MinGW
// GCC with the standard one. Writing [[no_unique_address]] directly therefore
// silently costs 8 bytes per use on one of the two Windows presets.

#ifdef __has_cpp_attribute
#if __has_cpp_attribute(msvc::no_unique_address)
#define EXCHANGE_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#elif __has_cpp_attribute(no_unique_address)
#define EXCHANGE_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif
#endif

#ifndef EXCHANGE_NO_UNIQUE_ADDRESS
#define EXCHANGE_NO_UNIQUE_ADDRESS
#endif

// --- symbol visibility ------------------------------------------------------
//
// One macro for every module. ELF and Mach-O have no import side, so default
// visibility is the whole story there (the tree hides everything else with
// -fvisibility=hidden). Windows has dllexport on one side and dllimport on the
// other, which one macro cannot tell apart across several libraries, so the
// Windows presets build the modules static and the macro is empty there.

#if EXCHANGE_GNU_LIKE && !EXCHANGE_WINDOWS
#define EXCHANGE_EXPORT __attribute__((visibility("default")))
#else
#define EXCHANGE_EXPORT
#endif

// NOLINTEND(cppcoreguidelines-macro-usage)

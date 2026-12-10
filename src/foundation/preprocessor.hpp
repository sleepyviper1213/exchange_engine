// PP_FOR_EACH is after David Mazieres, "Recursive macros with C++20
// __VA_OPT__": https://www.scs.stanford.edu/~dm/blog/va-opt.html
#pragma once

// NOLINTBEGIN(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum,modernize-macro-to-enum,readability-identifier-naming)

#define EXCHANGE_PP_STRINGIZE_I(...) #__VA_ARGS__
#define EXCHANGE_PP_STRINGIZE(...) EXCHANGE_PP_STRINGIZE_I(__VA_ARGS__)

#define EXCHANGE_PP_LPAREN() (
#define EXCHANGE_PP_RPAREN() )
#define EXCHANGE_PP_PARENS() ()
#define EXCHANGE_PP_COMMA() ,

#define EXCHANGE_PP_CAT_I(_XP, ...) _XP##__VA_ARGS__
#define EXCHANGE_PP_CAT(_XP, ...) EXCHANGE_PP_CAT_I(_XP, __VA_ARGS__)

#define EXCHANGE_PP_EXPAND(...) __VA_ARGS__
#define EXCHANGE_PP_EVAL(_MACRO, ...) _MACRO(__VA_ARGS__)
#define EXCHANGE_PP_EAT(...)

#define EXCHANGE_PP_IS_EMPTY_I(_BIT, ...) _BIT
#define EXCHANGE_PP_IS_EMPTY(...) EXCHANGE_PP_IS_EMPTY_I(__VA_OPT__(0, ) 1)

#define EXCHANGE_PP_IIF_0(_YP, ...) __VA_ARGS__
#define EXCHANGE_PP_IIF_1(_YP, ...) _YP
#define EXCHANGE_PP_IIF_EVAL(_MACRO, ...) _MACRO(__VA_ARGS__)
#define EXCHANGE_PP_IIF_CAT(_XP, ...) _XP##__VA_ARGS__
#define EXCHANGE_PP_IIF(_XP, _YP, ...)                                         \
	EXCHANGE_PP_IIF_EVAL(EXCHANGE_PP_IIF_CAT(EXCHANGE_PP_IIF_, _XP),           \
						 _YP,                                                  \
						 __VA_ARGS__)

#define EXCHANGE_PP_COMPL_0 1 // NOLINT(modernize-macro-to-enum)
#define EXCHANGE_PP_COMPL_1 0 // NOLINT(modernize-macro-to-enum)
#define EXCHANGE_PP_COMPL_CAT(_XP, ...) _XP##__VA_ARGS__
#define EXCHANGE_PP_COMPL(_BIT) EXCHANGE_PP_COMPL_CAT(EXCHANGE_PP_COMPL_, _BIT)

#define EXCHANGE_PP_COUNT(...)                                                 \
	EXCHANGE_PP_EXPAND(                                                        \
		EXCHANGE_PP_COUNT_I(__VA_ARGS__, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1))
#define EXCHANGE_PP_COUNT_I(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _NP, ...) \
	_NP

#define EXCHANGE_PP_FRONT_I(_A1, ...) _A1
#define EXCHANGE_PP_FRONT(...) __VA_OPT__(EXCHANGE_PP_FRONT_I(__VA_ARGS__))

// Used to check various properties of arguments
#define EXCHANGE_PP_CHECK_EXPAND(...) __VA_ARGS__
#define EXCHANGE_PP_CHECK_I(_XP, _NP, ...) _NP
#define EXCHANGE_PP_CHECK(...)                                                 \
	EXCHANGE_PP_CHECK_EXPAND(EXCHANGE_PP_CHECK_I(__VA_ARGS__, 0, ))
#define EXCHANGE_PP_PROBE_I(_XP, _NP, ...) _XP, _NP,
#define EXCHANGE_PP_PROBE(...) EXCHANGE_PP_PROBE_I(__VA_ARGS__, 1)

// PP switch statement
#define EXCHANGE_PP_CASE_LABEL_(_PREFIX, ...)                                  \
	EXCHANGE_PP_EVAL(                                                          \
		EXCHANGE_PP_CHECK,                                                     \
		EXCHANGE_PP_CAT(_PREFIX##_SWITCH_, EXCHANGE_PP_FRONT(__VA_ARGS__)),    \
		DEFAULT(EXCHANGE_PP_FRONT(__VA_ARGS__)), )
#define EXCHANGE_PP_CASE(_ARG) EXCHANGE_PP_PROBE(~, _ARG)
#define EXCHANGE_PP_SWITCH(_PREFIX, ...)                                       \
	EXCHANGE_PP_CAT(_PREFIX##_CASE_,                                           \
					EXCHANGE_PP_CASE_LABEL_(_PREFIX, __VA_ARGS__))

// Boolean logic
#define EXCHANGE_PP_NOT(_XP)                                                   \
	EXCHANGE_PP_CHECK(EXCHANGE_PP_CAT(EXCHANGE_PP_NOT_, _XP))
#define EXCHANGE_PP_NOT_0 EXCHANGE_PP_PROBE(~, 1)

#define EXCHANGE_PP_BOOL(_XP) EXCHANGE_PP_COMPL(EXCHANGE_PP_NOT(_XP))
#define EXCHANGE_PP_IF(_XP, _YP, ...)                                          \
	EXCHANGE_PP_IIF(EXCHANGE_PP_BOOL(_XP), _YP, __VA_ARGS__)

#define EXCHANGE_PP_WHEN(_XP, ...)                                             \
	EXCHANGE_PP_IF(_XP, EXCHANGE_PP_EXPAND, EXCHANGE_PP_EAT)(__VA_ARGS__)

////////////////////////////////////////////////////////////////////////////////
// EXCHANGE_PP_FOR_EACH
//   Inspired by "Recursive macros with C++20 __VA_OPT__", by David Mazières
//   https://www.scs.stanford.edu/~dm/blog/va-opt.html
#define EXCHANGE_PP_EXPAND_R3(...)                                             \
	EXCHANGE_PP_EXPAND(EXCHANGE_PP_EXPAND(                                     \
		EXCHANGE_PP_EXPAND(EXCHANGE_PP_EXPAND(__VA_ARGS__))))
#define EXCHANGE_PP_EXPAND_R2(...)                                             \
	EXCHANGE_PP_EXPAND_R3(EXCHANGE_PP_EXPAND_R3(                               \
		EXCHANGE_PP_EXPAND_R3(EXCHANGE_PP_EXPAND_R3(__VA_ARGS__))))
#define EXCHANGE_PP_EXPAND_R1(...)                                             \
	EXCHANGE_PP_EXPAND_R2(EXCHANGE_PP_EXPAND_R2(                               \
		EXCHANGE_PP_EXPAND_R2(EXCHANGE_PP_EXPAND_R2(__VA_ARGS__))))
#define EXCHANGE_PP_EXPAND_R(...)                                              \
	EXCHANGE_PP_EXPAND_R1(EXCHANGE_PP_EXPAND_R1(                               \
		EXCHANGE_PP_EXPAND_R1(EXCHANGE_PP_EXPAND_R1(__VA_ARGS__))))

#define EXCHANGE_PP_FOR_EACH_AGAIN() EXCHANGE_PP_FOR_EACH_HELPER
#define EXCHANGE_PP_FOR_EACH_HELPER(_MACRO, _A1, ...)                          \
	_MACRO(_A1)                                                                \
	__VA_OPT__(                                                                \
		EXCHANGE_PP_FOR_EACH_AGAIN EXCHANGE_PP_PARENS()(_MACRO,                \
														__VA_ARGS__)) /**/
#define EXCHANGE_PP_FOR_EACH(_MACRO, ...)                                      \
	__VA_OPT__(EXCHANGE_PP_EXPAND_R(                                           \
		EXCHANGE_PP_FOR_EACH_HELPER(_MACRO, __VA_ARGS__)))

////////////////////////////////////////////////////////////////////////////////

#define EXCHANGE_PP_BACK_AGAIN() EXCHANGE_PP_BACK_I
#define EXCHANGE_PP_BACK_I(_A1, ...)                                           \
	EXCHANGE_PP_FRONT(__VA_OPT__(, ) _A1, )                                    \
	__VA_OPT__(EXCHANGE_PP_BACK_AGAIN EXCHANGE_PP_PARENS()(__VA_ARGS__))
#define EXCHANGE_PP_BACK(...)                                                  \
	__VA_OPT__(EXCHANGE_PP_EXPAND_R(EXCHANGE_PP_BACK_I(__VA_ARGS__)))

#define EXCHANGE_PP_TAIL(_IGN, ...) __VA_ARGS__

#define EXCHANGE_PP_REPEAT_I(_N, _MACRO, ...)                                  \
	EXCHANGE_PP_REPEAT_##_N(_MACRO, __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_0(_MACRO, ...)
#define EXCHANGE_PP_REPEAT_1(_MACRO, ...) _MACRO(0 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_2(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_1(_MACRO, __VA_ARGS__)                                  \
	_MACRO(1 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_3(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_2(_MACRO, __VA_ARGS__)                                  \
	_MACRO(2 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_4(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_3(_MACRO, __VA_ARGS__)                                  \
	_MACRO(3 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_5(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_4(_MACRO, __VA_ARGS__)                                  \
	_MACRO(4 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_6(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_5(_MACRO, __VA_ARGS__)                                  \
	_MACRO(5 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_7(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_6(_MACRO, __VA_ARGS__)                                  \
	_MACRO(6 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_8(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_7(_MACRO, __VA_ARGS__)                                  \
	_MACRO(7 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_9(_MACRO, ...)                                      \
	EXCHANGE_PP_REPEAT_8(_MACRO, __VA_ARGS__)                                  \
	_MACRO(8 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT_10(_MACRO, ...)                                     \
	EXCHANGE_PP_REPEAT_9(_MACRO, __VA_ARGS__)                                  \
	_MACRO(9 __VA_OPT__(, ) __VA_ARGS__)
#define EXCHANGE_PP_REPEAT(_N, _MACRO, ...)                                    \
	EXCHANGE_PP_REPEAT_I(_N, _MACRO, __VA_ARGS__)
// NOLINTEND(cppcoreguidelines-macro-usage,cppcoreguidelines-macro-to-enum,modernize-macro-to-enum,readability-identifier-naming)

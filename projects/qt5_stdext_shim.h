// Qt 5 with a recent MSVC (VS 2026, compiler 19.50 and later): Qt 5's qcompilerdetection.h
// uses stdext::make_checked_array_iterator and stdext::make_unchecked_array_iterator for
// MSVC, which the MSVC STL no longer has. CMakeLists.txt force-includes this header only
// when the compiler lacks them (Qt 5 builds); the plain pointer works the same.
#pragma once
#ifdef __cplusplus
#include <cstddef>
namespace stdext
{
	template<class T> T make_checked_array_iterator(T x, std::size_t) { return x; }
	template<class T> T make_unchecked_array_iterator(T x) { return x; }
}
#endif

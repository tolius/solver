cmake_minimum_required (VERSION 3.13.0)

# LosingLoeser for atomic (the same C API as the antichess one in ../losingloeser)
project(losingloeser_atomic LANGUAGES C)

if(ARCH_FLAGS)
	if (WIN32)
		set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -arch:${ARCH_FLAGS}")
	else()
		set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=${ARCH_FLAGS}")
	endif()
endif()

file(GLOB SRC_LL
	*.c
	*.h
)
set(LL_SRC ${SRC_LL})
SOURCE_GROUP ("src" FILES ${LL_SRC})

add_library(${PROJECT_NAME}
	${LL_SRC}
)

target_include_directories(${PROJECT_NAME}
	PRIVATE ../tb/egtb
)

target_compile_definitions(${PROJECT_NAME}
	PUBLIC HAS_POPCNT
)

target_link_libraries(${PROJECT_NAME}
	egtb
)

if (WIN32)
	target_compile_options(${PROJECT_NAME}
		PRIVATE "/Ox"
		PRIVATE "/GL"
	)
else()
	target_compile_definitions(${PROJECT_NAME}
		PRIVATE NDEBUG
	)
	target_compile_options(${PROJECT_NAME}
		PRIVATE "-Ofast"
		PRIVATE "-flto"
		PRIVATE "-march=${ARCH_FLAGS}"
	)
endif()

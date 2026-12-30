cmake_minimum_required(VERSION 3.20)
project(btui VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(BTUI_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(BTUI_BUILD_TESTS "Build the test executables (OFF = browser only, fast compile)" ON)

# Only system libraries are linked; everything else is written in this repo.
find_package(OpenSSL 3.0 REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

add_executable(btui
  src/main.cpp
  src/log.cpp
  src/term/screen.cpp
  src/term/term.cpp
  src/net/url.cpp
  src/net/http1.cpp
  src/net/cors.cpp
  src/net/fetch.cpp
  src/js/parser.cpp
  src/js/interpreter.cpp
  src/js/builtins.cpp
  src/js/value.cpp
  src/js/regexp.cpp
  src/js/json.cpp
  src/html/dom.cpp
  src/html/entities.cpp
  src/html/charset.cpp
  src/html/tokenizer.cpp
  src/html/parser.cpp
  src/html/text.cpp
  src/html/style.cpp
  src/html/css_base.cpp
  src/html/css_shorthand.cpp
  src/html/css_longhand.cpp
  src/html/css_props.cpp
  src/html/css_selectors.cpp
  src/html/css_parse.cpp
  src/html/layout.cpp
  src/html/page.cpp
  src/dom/bootstrap.cpp
  src/dom/scripting.cpp
  src/xml/xml.cpp
  src/svg/svg.cpp
  src/image/png.cpp
  src/image/gif.cpp
  src/image/jpeg.cpp
  src/image/decode.cpp
  src/image/art.cpp
  src/app/loader.cpp
  src/app/browser.cpp
)

target_include_directories(btui PRIVATE src)
target_link_libraries(btui PRIVATE OpenSSL::SSL OpenSSL::Crypto ZLIB::ZLIB Threads::Threads)
target_compile_options(btui PRIVATE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
)

if(BTUI_SANITIZE)
  target_compile_options(btui PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(btui PRIVATE -fsanitize=address,undefined)
endif()

include(CTest)
if(BUILD_TESTING AND BTUI_BUILD_TESTS)
  add_executable(btui_url_test tests/unit_url.cpp src/net/url.cpp)
  target_include_directories(btui_url_test PRIVATE src)
  target_compile_options(btui_url_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_url_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_url_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_url COMMAND btui_url_test)

  add_executable(btui_screen_test tests/unit_screen.cpp src/term/screen.cpp)
  target_include_directories(btui_screen_test PRIVATE src)
  target_compile_options(btui_screen_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_screen_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_screen_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_screen COMMAND btui_screen_test)

  add_executable(btui_wasm_test tests/unit_wasm.cpp
    src/wasm/decode.cpp
    src/wasm/validate.cpp
    src/wasm/interpreter.cpp
  )
  target_include_directories(btui_wasm_test PRIVATE src)
  target_compile_options(btui_wasm_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_wasm_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_wasm_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_wasm COMMAND btui_wasm_test)

  add_executable(btui_cors_test tests/unit_cors.cpp
    src/net/cors.cpp
    src/net/url.cpp
  )
  target_include_directories(btui_cors_test PRIVATE src)
  target_compile_options(btui_cors_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_cors_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_cors_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_cors COMMAND btui_cors_test)

  add_executable(btui_js_test tests/unit_js.cpp
    src/js/parser.cpp
    src/js/interpreter.cpp
    src/js/builtins.cpp
    src/js/value.cpp
    src/js/regexp.cpp
    src/js/json.cpp
  )
  target_include_directories(btui_js_test PRIVATE src)
  target_compile_options(btui_js_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_js_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_js_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_js COMMAND btui_js_test)

  add_executable(btui_dom_test tests/unit_dom.cpp
    src/dom/bootstrap.cpp
    src/dom/scripting.cpp
    src/html/layout.cpp
    src/html/dom.cpp
    src/html/entities.cpp
    src/html/charset.cpp
    src/html/tokenizer.cpp
    src/html/parser.cpp
    src/html/text.cpp
    src/html/style.cpp
    src/html/css_base.cpp
    src/html/css_shorthand.cpp
    src/html/css_longhand.cpp
    src/html/css_props.cpp
    src/html/css_selectors.cpp
    src/html/css_parse.cpp
    src/term/screen.cpp
    src/xml/xml.cpp
    src/svg/svg.cpp
    src/image/png.cpp
    src/image/gif.cpp
    src/image/jpeg.cpp
    src/image/decode.cpp
    src/image/art.cpp
    src/net/url.cpp
    src/net/http1.cpp
    src/net/cors.cpp
    src/net/fetch.cpp
    src/js/parser.cpp
    src/js/interpreter.cpp
    src/js/builtins.cpp
    src/js/value.cpp
    src/js/regexp.cpp
    src/js/json.cpp
  )
  target_link_libraries(btui_dom_test PRIVATE OpenSSL::SSL OpenSSL::Crypto ZLIB::ZLIB Threads::Threads)
  target_include_directories(btui_dom_test PRIVATE src)
  target_compile_options(btui_dom_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_dom_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_dom_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_dom COMMAND btui_dom_test)

  add_executable(btui_runtime_test tests/unit_runtime.cpp
    src/dom/bootstrap.cpp
    src/dom/scripting.cpp
    src/html/layout.cpp
    src/html/dom.cpp
    src/html/entities.cpp
    src/html/charset.cpp
    src/html/tokenizer.cpp
    src/html/parser.cpp
    src/html/text.cpp
    src/html/style.cpp
    src/html/css_base.cpp
    src/html/css_shorthand.cpp
    src/html/css_longhand.cpp
    src/html/css_props.cpp
    src/html/css_selectors.cpp
    src/html/css_parse.cpp
    src/term/screen.cpp
    src/xml/xml.cpp
    src/svg/svg.cpp
    src/image/png.cpp
    src/image/gif.cpp
    src/image/jpeg.cpp
    src/image/decode.cpp
    src/image/art.cpp
    src/net/url.cpp
    src/net/http1.cpp
    src/net/cors.cpp
    src/net/fetch.cpp
    src/js/parser.cpp
    src/js/interpreter.cpp
    src/js/builtins.cpp
    src/js/value.cpp
    src/js/regexp.cpp
    src/js/json.cpp
  )
  target_link_libraries(btui_runtime_test PRIVATE OpenSSL::SSL OpenSSL::Crypto ZLIB::ZLIB Threads::Threads)
  target_include_directories(btui_runtime_test PRIVATE src)
  target_compile_options(btui_runtime_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_runtime_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_runtime_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_runtime COMMAND btui_runtime_test)

  add_executable(btui_wasm_spec tests/wasm/spec_runner.cpp
    src/wasm/decode.cpp
    src/wasm/validate.cpp
    src/wasm/interpreter.cpp
  )
  target_include_directories(btui_wasm_spec PRIVATE src)
  target_compile_options(btui_wasm_spec PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_wasm_spec PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_wasm_spec PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME wasm_spec_smoke
    COMMAND btui_wasm_spec ${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/smoke.wast)
  add_test(NAME wasm_spec_numeric
    COMMAND btui_wasm_spec ${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm/numeric.wast)

  add_executable(btui_html_test tests/unit_html.cpp
    src/html/dom.cpp
    src/html/entities.cpp
    src/html/charset.cpp
    src/html/tokenizer.cpp
    src/html/parser.cpp
    src/html/text.cpp
    src/html/style.cpp
    src/html/css_base.cpp
    src/html/css_shorthand.cpp
    src/html/css_longhand.cpp
    src/html/css_props.cpp
    src/html/css_selectors.cpp
    src/html/css_parse.cpp
    src/html/layout.cpp
    src/html/page.cpp
    src/term/screen.cpp
    src/net/url.cpp
    src/xml/xml.cpp
    src/svg/svg.cpp
    src/image/png.cpp
    src/image/gif.cpp
  src/image/jpeg.cpp
    src/image/decode.cpp
    src/image/art.cpp
  )
  target_link_libraries(btui_html_test PRIVATE ZLIB::ZLIB)
  target_include_directories(btui_html_test PRIVATE src)
  target_compile_options(btui_html_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_html_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_html_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_html COMMAND btui_html_test)

  add_executable(btui_css_layout_test tests/unit_css_layout.cpp
    src/html/dom.cpp
    src/html/entities.cpp
    src/html/charset.cpp
    src/html/tokenizer.cpp
    src/html/parser.cpp
    src/html/text.cpp
    src/html/style.cpp
    src/html/css_base.cpp
    src/html/css_shorthand.cpp
    src/html/css_longhand.cpp
    src/html/css_props.cpp
    src/html/css_selectors.cpp
    src/html/css_parse.cpp
    src/html/layout.cpp
    src/html/page.cpp
    src/term/screen.cpp
    src/net/url.cpp
    src/xml/xml.cpp
    src/svg/svg.cpp
    src/image/png.cpp
    src/image/gif.cpp
    src/image/jpeg.cpp
    src/image/decode.cpp
    src/image/art.cpp
  )
  target_link_libraries(btui_css_layout_test PRIVATE ZLIB::ZLIB)
  target_include_directories(btui_css_layout_test PRIVATE src)
  target_compile_options(btui_css_layout_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_css_layout_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_css_layout_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME unit_css_layout COMMAND btui_css_layout_test)

  add_executable(btui_html5lib_test tests/html5lib_runner.cpp
    src/html/dom.cpp
    src/html/entities.cpp
    src/html/charset.cpp
    src/html/tokenizer.cpp
    src/html/parser.cpp
    src/html/text.cpp
    src/html/style.cpp
    src/html/css_base.cpp
    src/html/css_shorthand.cpp
    src/html/css_longhand.cpp
    src/html/css_props.cpp
    src/html/css_selectors.cpp
    src/html/css_parse.cpp
    src/html/page.cpp
    src/net/url.cpp
    src/xml/xml.cpp
    src/svg/svg.cpp
    src/image/png.cpp
    src/image/gif.cpp
  src/image/jpeg.cpp
    src/image/decode.cpp
    src/image/art.cpp
    src/term/screen.cpp
  )
  target_link_libraries(btui_html5lib_test PRIVATE ZLIB::ZLIB)
  target_include_directories(btui_html5lib_test PRIVATE src)
  target_compile_definitions(btui_html5lib_test PRIVATE
    BTUI_HTML5LIB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/html5lib-tests/tree-construction")
  target_compile_options(btui_html5lib_test PRIVATE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  )
  if(BTUI_SANITIZE)
    target_compile_options(btui_html5lib_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(btui_html5lib_test PRIVATE -fsanitize=address,undefined)
  endif()
  add_test(NAME html5lib COMMAND btui_html5lib_test)

  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME tui_smoke
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/tui_smoke.py $<TARGET_FILE:btui>)
    add_test(NAME http_smoke
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/http_smoke.py $<TARGET_FILE:btui>)
    add_test(NAME html_smoke
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/html_smoke.py $<TARGET_FILE:btui>)
  endif()
endif()

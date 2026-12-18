# iOS: raylib-д iOS-ийн платформ байхгүй тул SDL2-ийн давхаргаар (PLATFORM_DESKTOP_SDL) хөрвүүлнэ: SDL2 нь iOS-ийн
# цонх (UIKit), OpenGL ES 3.0, хүрэлт, гар, дууг гүйцэтгэнэ. raylib-ийн CMake нь SDL горимд SDL2-ийг системээс хайдаг
# тул raylib-ийн эх файлуудаас өөрөө сан угсарна. CMakeLists.txt-ээс include хийнэ (raylib_SOURCE_DIR тохируулна).
enable_language(OBJC OBJCXX)
# App Store-ийн archive-д сангууд (SDL2, raylib, ENet) суулгагдахгүй: эс бөгөөс Xcode "Generic Archive" үүсгэж .ipa гарахгүй
set(CMAKE_XCODE_ATTRIBUTE_SKIP_INSTALL "YES")

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    SDL2
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-2.32.10
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(SDL2)

FetchContent_Declare(
    raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG 5.5
    SOURCE_SUBDIR ios-no-cmake # (raylib-ийн өөрийн CMake-ийг ажиллуулахгүй: эх файлууд л)
)
FetchContent_MakeAvailable(raylib)

# SDL-ийн iOS цонх (UIKit) өөрийн framebuffer-т зурдаг: дугаар нь 0 биш. raylib render texture-ээс (EndTextureMode)
# буцахдаа 0-ийг холбодог тул тоглоомын бүх зураг (дотоод 720p зураг, сүүдэр, бүдэгрүүлэлт) дэлгэцэнд гардаггүй, апп
# хоосон дэлгэцтэй нээгддэг байсан (App Store-ийн шалгалт). 0-ийн оронд цонхны framebuffer-ийг холбоно:
# zmDefaultFramebuffer-ийг src/PlatformIos.mm InitWindow-ийн дараа SDL-ээс авч тохируулна.
set(RLGL_IOS_HEADER ${raylib_SOURCE_DIR}/src/rlgl.h)
file(READ ${RLGL_IOS_HEADER} RLGL_IOS_TEXT)
if(NOT RLGL_IOS_TEXT MATCHES "zmDefaultFramebuffer")
    string(REPLACE "glBindFramebuffer(GL_FRAMEBUFFER, 0)" "glBindFramebuffer(GL_FRAMEBUFFER, zmDefaultFramebuffer)"
           RLGL_IOS_PATCHED "${RLGL_IOS_TEXT}")
    string(REPLACE "#if defined(RLGL_IMPLEMENTATION)"
           "#if defined(RLGL_IMPLEMENTATION)\nextern unsigned int zmDefaultFramebuffer; // iOS: SDL-ийн цонхны framebuffer (src/PlatformIos.mm)"
           RLGL_IOS_PATCHED "${RLGL_IOS_PATCHED}")
    file(WRITE ${RLGL_IOS_HEADER} "${RLGL_IOS_PATCHED}")
    message(STATUS "raylib: iOS window framebuffer instead of 0")
endif()

# InitWindow(0, 0): SDL iOS-ийн цонхыг бүтэн дэлгэцээр нээдэг ч raylib-ийн SDL платформ хэмжээг 0 x 0 гэж үлдээдэг
# (Android-ийн платформ шиг дэлгэцийн хэмжээг авдаггүй) -> viewport 0 x 0, дэлгэц хар. GL-ийн бодит хэмжээг авна.
set(RCORE_SDL_FILE ${raylib_SOURCE_DIR}/src/platforms/rcore_desktop_sdl.c)
file(READ ${RCORE_SDL_FILE} RCORE_SDL_TEXT)
if(NOT RCORE_SDL_TEXT MATCHES "zmDrawableSize")
    set(RCORE_SDL_ANCHOR "        CORE.Window.render.width = CORE.Window.screen.width;")
    string(FIND "${RCORE_SDL_TEXT}" "${RCORE_SDL_ANCHOR}" RCORE_SDL_AT)
    if(RCORE_SDL_AT EQUAL -1)
        message(FATAL_ERROR "raylib: rcore_desktop_sdl.c screen size anchor not found")
    endif()
    string(REPLACE "${RCORE_SDL_ANCHOR}"
           "        if ((CORE.Window.screen.width == 0) || (CORE.Window.screen.height == 0)) // zmDrawableSize (iOS: бүтэн дэлгэц)
        {
            int zmW = 0, zmH = 0;
            SDL_GL_GetDrawableSize(platform.window, &zmW, &zmH);
            CORE.Window.screen.width = zmW;
            CORE.Window.screen.height = zmH;
        }
${RCORE_SDL_ANCHOR}"
           RCORE_SDL_TEXT "${RCORE_SDL_TEXT}")
    file(WRITE ${RCORE_SDL_FILE} "${RCORE_SDL_TEXT}")
    message(STATUS "raylib: iOS full-screen size from SDL")
endif()
# Кадр бүрийг дэлгэц рүү илгээхийн өмнө src/PlatformIos.mm-ийн zmBeforeSwap: SDL-ийн renderbuffer-ийг буцааж холбоно
# (raylib 0 болгож үлдээдэг; эс бөгөөс дэлгэц хар)
file(READ ${RCORE_SDL_FILE} RCORE_SDL_TEXT)
if(NOT RCORE_SDL_TEXT MATCHES "zmBeforeSwap")
    set(RCORE_SWAP_ANCHOR "void SwapScreenBuffer(void)
{
    SDL_GL_SwapWindow(platform.window);")
    string(FIND "${RCORE_SDL_TEXT}" "${RCORE_SWAP_ANCHOR}" RCORE_SWAP_AT)
    if(RCORE_SWAP_AT EQUAL -1)
        message(FATAL_ERROR "raylib: rcore_desktop_sdl.c SwapScreenBuffer anchor not found")
    endif()
    string(REPLACE "${RCORE_SWAP_ANCHOR}"
           "extern void zmBeforeSwap(void);
void SwapScreenBuffer(void)
{
    zmBeforeSwap();
    SDL_GL_SwapWindow(platform.window);"
           RCORE_SDL_TEXT "${RCORE_SDL_TEXT}")
    file(WRITE ${RCORE_SDL_FILE} "${RCORE_SDL_TEXT}")
    message(STATUS "raylib: iOS renderbuffer rebound before swap")
endif()

set(RAYLIB_SRC ${raylib_SOURCE_DIR}/src)
add_library(raylib STATIC
    ${RAYLIB_SRC}/rcore.c
    ${RAYLIB_SRC}/rshapes.c
    ${RAYLIB_SRC}/rtextures.c
    ${RAYLIB_SRC}/rtext.c
    ${RAYLIB_SRC}/rmodels.c
    ${RAYLIB_SRC}/raudio.c
    ${RAYLIB_SRC}/utils.c
)
# miniaudio iOS дээр AVAudioSession-ийг тохируулахын тулд Objective-C-ээр хөрвөх ёстой
set_source_files_properties(${RAYLIB_SRC}/raudio.c PROPERTIES LANGUAGE OBJC)
target_compile_definitions(raylib
    PUBLIC PLATFORM_DESKTOP_SDL GRAPHICS_API_OPENGL_ES3
    PRIVATE SUPPORT_FILEFORMAT_JPG=1 GLES_SILENCE_DEPRECATION GL_SILENCE_DEPRECATION)
# ios/include: <GLES3/gl3.h> -> OpenGLES.framework (rlgl.h Khronos-ийн нэрээр дууддаг)
target_include_directories(raylib PUBLIC ${RAYLIB_SRC} ${CMAKE_SOURCE_DIR}/ios/include)
target_link_libraries(raylib PUBLIC SDL2::SDL2-static "-framework OpenGLES" "-framework AVFoundation"
                      "-framework AudioToolbox" "-framework CoreAudio")

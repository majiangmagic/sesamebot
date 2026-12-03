enable_language(RC)

set(webview_version 1.0.3856.49)
set(webview_dir "${CMAKE_BINARY_DIR}/dependencies/webview2-${webview_version}")
if(NOT EXISTS "${webview_dir}/build/native/include/WebView2.h")
    set(webview_package "${CMAKE_BINARY_DIR}/dependencies/webview2-${webview_version}.nupkg")
    file(DOWNLOAD
        "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${webview_version}/microsoft.web.webview2.${webview_version}.nupkg"
        "${webview_package}"
        TLS_VERIFY ON
        EXPECTED_HASH SHA256=bc0f76eb911b569838dc4aa8f8d325269b966bedb592863d26211aef3a099f1a
        TIMEOUT 60)
    file(ARCHIVE_EXTRACT INPUT "${webview_package}" DESTINATION "${webview_dir}")
endif()

add_executable(sesame-console WIN32 Window.cpp Window.rc)
target_include_directories(sesame-console SYSTEM PRIVATE "${webview_dir}/build/native/include")
target_link_options(sesame-console PRIVATE /MANIFEST:NO)
target_link_libraries(sesame-console PRIVATE dwmapi ole32 shell32 user32 gdi32
    "${webview_dir}/build/native/x64/WebView2LoaderStatic.lib")

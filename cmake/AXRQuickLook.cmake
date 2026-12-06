set(axr_quicklook_plist "${CMAKE_CURRENT_BINARY_DIR}/AXRQuickLook.plist")
set(axr_quicklook_entitlements "${CMAKE_CURRENT_SOURCE_DIR}/dist/mac/AXRQuickLook.entitlements")
configure_file(dist/mac/AXRQuickLook.plist.in "${axr_quicklook_plist}" @ONLY)

add_executable(FovelleAXRPreview MACOSX_BUNDLE src/axrquicklook.mm src/axrpreview.mm)
set_source_files_properties(src/axrquicklook.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_compile_options(FovelleAXRPreview PRIVATE -fapplication-extension)
target_link_options(FovelleAXRPreview PRIVATE -Wl,-e,_NSExtensionMain)
target_link_libraries(FovelleAXRPreview PRIVATE "-framework AppKit" "-framework CoreImage"
    "-framework ImageIO" "-framework QuickLookUI" "-framework UniformTypeIdentifiers")

set(axr_quicklook_output "${CMAKE_CURRENT_BINARY_DIR}")
if(CMAKE_CONFIGURATION_TYPES)
    string(APPEND axr_quicklook_output "/$<CONFIG>")
endif()
set_target_properties(FovelleAXRPreview PROPERTIES
    AUTOMOC OFF AUTORCC OFF AUTOUIC OFF
    BUNDLE_EXTENSION appex
    MACOSX_BUNDLE_INFO_PLIST "${axr_quicklook_plist}"
    RUNTIME_OUTPUT_DIRECTORY "${axr_quicklook_output}/Fovelle.app/Contents/PlugIns"
    XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${axr_quicklook_entitlements}")
set_property(TARGET FovelleAXRPreview APPEND PROPERTY LINK_DEPENDS "${axr_quicklook_entitlements}")
if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
    add_custom_command(TARGET FovelleAXRPreview POST_BUILD
        COMMAND /usr/bin/codesign --force --sign - --entitlements "${axr_quicklook_entitlements}"
            "$<TARGET_BUNDLE_DIR:FovelleAXRPreview>"
        VERBATIM)
endif()
add_dependencies(Fovelle FovelleAXRPreview)

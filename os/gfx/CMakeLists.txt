idf_component_register(SRCS "src/gfx_frame.c" "src/gfx_raster.c" "src/fonts.c" "src/icons.c"
                       INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -ffast-math)
if(GFX_PROFILE)
    target_compile_definitions(${COMPONENT_LIB} PUBLIC GFX_PROFILE=1)
endif()

-- Cross-compiles on Linux with the toolchain of the FO76Variants project.
-- lib, toolchains and xmake-repo are symlinks into it.
includes("toolchains/clang-cl-xwin.lua")

if is_host("linux") then
    set_toolchains("clang-cl-xwin")
    add_repositories("fo76loader-local xmake-repo")
end

includes("lib/commonlibf4")

target("FO76Loader")
    set_kind("shared")
    set_languages("c++23")
    set_filename("FO76Loader.dll")
    add_rules("commonlibf4.plugin", {
        name    = "FO76Loader",
        author  = "Viktor",
        version = "0.7.0"
    })
    add_includedirs("src", "core")
    add_files("src/*.cpp", "core/*.cpp")
    set_optimize("faster")  -- without it the compiler does not optimise at all
    add_defines("NDEBUG")
    add_defines("WIN32_LEAN_AND_MEAN", "NOMINMAX", "NOGDI")
    add_cxflags("/permissive-", "/wd4200", "/wd4201", "/wd4324", "/EHsc")
    add_syslinks("version", "ole32", "oleaut32", "user32", "bcrypt", "crypt32")

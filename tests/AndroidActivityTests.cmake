# The Android activity (android/java/org/pakalengine/PakalActivity.java) as the engine needs it on a phone, read from its
# source (no device in the test run): the screen is kept on while the game is in front. Without it a match played on a
# gamepad, with no touch, turned the screen off at the device's timeout and paused the game.
#   cmake -DPAKAL_ROOT=<repo> -P AndroidActivityTests.cmake
file(READ "${PAKAL_ROOT}/android/java/org/pakalengine/PakalActivity.java" activity)
string(FIND "${activity}" "protected void onCreate(" create)
if(create LESS 0)
    message(FATAL_ERROR "FAIL PakalActivity has no onCreate")
endif()
string(SUBSTRING "${activity}" ${create} 1500 body)
string(FIND "${body}" "FLAG_KEEP_SCREEN_ON" keep)
if(keep LESS 0)
    message(FATAL_ERROR "FAIL PakalActivity.onCreate does not keep the screen on (WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)")
endif()
message(STATUS "ok   the activity keeps the screen on while the game is in front")

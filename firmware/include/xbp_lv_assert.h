/* Included by LVGL's lv_assert.h (CONFIG_LV_ASSERT_HANDLER_INCLUDE) just before it uses LV_ASSERT_HANDLER.
 * A failed LVGL assert (for example an allocation) stops with a backtrace instead of LVGL's default while(1). */
#undef LV_ASSERT_HANDLER
#define LV_ASSERT_HANDLER __builtin_trap();

#pragma once
void orb_test_log_info(const char *tag, const char *format, ...);
#define ESP_LOGI(...) orb_test_log_info(__VA_ARGS__)

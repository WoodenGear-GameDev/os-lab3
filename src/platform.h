#ifndef PLATFORM_H
#define PLATFORM_H

#include <cstddef>
#include <cstdint>

void format_time_ms(char *buf, std::size_t size);
int64_t mono_ms();
void sleep_ms(int64_t ms);
int64_t my_pid();
bool self_path(char *buf, std::size_t size);

#endif

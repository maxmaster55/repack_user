// Runs an external decoder.
#pragma once

#include "io.h"

#include <atomic>

// Feeds `data` to the command's stdin and its stdout to `out`. Throws if the command fails,
// with the end of its stderr. Its "progress" lines are dropped. Kills it if `cancel` is set.
void run_filter(const std::vector<std::string>& command, const Byte* data, size_t size, Writer& out,
                const std::atomic<bool>& cancel);

// Runs the command in directory `dir` without input. Throws like run_filter().
void run_command(const std::vector<std::string>& command, const std::string& dir);

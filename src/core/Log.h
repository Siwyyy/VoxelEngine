#pragma once

namespace voxl
{
    class Log
    {
    public:
        // Currently only initializes the console
        static void init();

        // Future logging methods can be added here, e.g.:
        // static void info(const std::string& message);
        // static void error(const std::string& message);
    };
} // namespace voxl
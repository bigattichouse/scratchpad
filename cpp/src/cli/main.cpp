#include "scratchpad_cli.hpp"
#include "logging/logger.hpp"

#include <iostream>
#include <exception>
#include <string>

int main(int argc, char* argv[]) {
    try {
        // Initialize logging for CLI
        scratchpad::Logger& logger = scratchpad::Logger::instance();
        logger.set_level(scratchpad::LogLevel::Info);
        
        // Apply -q/-v before the services are built, so their start-up
        // messages honour it too (ScratchpadCLI::run() parses them again).
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "-q" || arg == "--quiet") logger.set_level(scratchpad::LogLevel::Error);
            if (arg == "-v" || arg == "--verbose") logger.set_level(scratchpad::LogLevel::Debug);
        }
        
        // Create and run CLI
        scratchpad::cli::ScratchpadCLI cli;
        return cli.run(argc, argv);
        
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << std::endl;
        return 1;
    } catch (...) {
        std::cerr << "Unknown fatal error occurred" << std::endl;
        return 1;
    }
}
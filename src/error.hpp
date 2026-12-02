#pragma once

#include <stdexcept>
#include <string>
#include <vector>

namespace saturn {

// A failure with a top-level message and an optional cause chain, rendered the
// way anyhow renders errors in the Rust original.
class Error : public std::runtime_error {
public:
    explicit Error(std::string message, std::vector<std::string> causes = {});

    const std::vector<std::string>& causes() const noexcept { return causes_; }

    // "message" followed by a "Caused by:" block, matching anyhow's Debug output.
    std::string debug_string() const;

private:
    std::vector<std::string> causes_;
};

}  // namespace saturn

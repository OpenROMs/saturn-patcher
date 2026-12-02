#include "error.hpp"

#include <utility>

namespace saturn {

Error::Error(std::string message, std::vector<std::string> causes)
    : std::runtime_error(std::move(message)), causes_(std::move(causes)) {}

std::string Error::debug_string() const {
    std::string out = what();
    if (causes_.empty()) {
        return out;
    }
    out += "\n\nCaused by:\n";
    if (causes_.size() == 1) {
        out += "    " + causes_.front();
    } else {
        for (std::size_t i = 0; i < causes_.size(); ++i) {
            out += "    " + std::to_string(i) + ": " + causes_[i];
            if (i + 1 != causes_.size()) {
                out += "\n";
            }
        }
    }
    return out;
}

}  // namespace saturn

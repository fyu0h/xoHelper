#pragma once

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace wpx {

class IpcClient {
public:
    static std::optional<nlohmann::json> SendCommand(const nlohmann::json& request,
                                                     std::string& out_error);
};

}  // namespace wpx

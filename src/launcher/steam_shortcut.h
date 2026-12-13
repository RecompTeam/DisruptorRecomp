#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace disruptor::launcher::steam {

struct Profile {
    std::filesystem::path file;
    std::string label;
    bool installed = false;
    bool direct = true;
    std::string error;
};

std::vector<Profile> profiles();
std::filesystem::path launcher();
void save(const Profile& profile, const std::filesystem::path& executable,
          const std::filesystem::path& data, bool direct, bool remove);

} // namespace disruptor::launcher::steam

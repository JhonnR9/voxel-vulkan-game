#pragma once

#include <filesystem>
#include <string>
#include <system_error>

namespace vox {

inline std::string runtime_data_file(const std::string& assets_dir, const std::string& filename) {
	const std::filesystem::path data_dir = std::filesystem::path(assets_dir) / "data";
	const std::filesystem::path studio_output = data_dir / "studio_output" / filename;
	std::error_code ec;
	if (std::filesystem::is_regular_file(studio_output, ec)) {
		return studio_output.string();
	}
	return (data_dir / filename).string();
}

} // namespace vox

#pragma once

#include "studio_data.h"
#include "studio_pickers.h"
#include "../biome_editor/editor_ui.h"
#include "render/renderer.h"

#include <nlohmann/json.hpp>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace studio {

using MobJson = nlohmann::json;

struct StudioMob {
	std::string id;
	std::string file_path;
	MobJson data = MobJson::object();
	bool valid = true;
	bool dirty = false;
	std::string load_error;
};

class MobDataStore {
public:
	bool load(const std::string& assets_dir, std::string& out_error);
	bool save(std::string& out_error);
	ValidationResult validate() const;

	StudioMob* find(const std::string& id);
	const StudioMob* find(const std::string& id) const;
	bool create(const std::string& requested_id, std::string& out_error);
	bool duplicate(const std::string& source_id, const std::string& new_id, std::string& out_error);
	bool erase(const std::string& id, std::string& out_error);
	void mark_dirty(StudioMob& mob) { mob.dirty = true; dirty_ = true; }

	const std::vector<StudioMob>& mobs() const { return mobs_; }
	std::vector<StudioMob>& mobs() { return mobs_; }
	const std::string& root_dir() const { return root_dir_; }
	bool dirty() const { return dirty_; }

	static MobJson make_default(const std::string& id);
	static bool valid_id(const std::string& id);
	static ValidationResult validate_definition(const StudioMob& mob);

private:
	std::string root_dir_;
	std::vector<StudioMob> mobs_;
	std::vector<std::string> pending_deletions_;
	std::vector<std::string> pending_audio_deletions_;
	std::vector<std::string> pending_texture_deletions_;
	bool dirty_ = false;

	static bool write_atomic(const std::string& path, const std::string& contents, std::string& out_error);
};

class MobsEditorPanel {
public:
	using ToastFn = std::function<void(const std::string&, const vox::Vec4&)>;

	void draw(vox::Renderer& renderer, editor::ImmediateUI& ui, MobDataStore& mobs,
			  StudioDataStore& data, StudioPickers& pickers, const editor::UIInput& input,
			  const editor::Rect& area, const ToastFn& toast);

private:
	std::string selected_id_;
	std::string search_;
	std::string category_filter_;
	std::string sort_by_ = "Name";
	std::string active_section_ = "Identification";
	float list_scroll_ = 0.0f;
	float detail_scroll_ = 0.0f;
	std::string biome_registry_path_;
	std::filesystem::file_time_type biome_registry_write_time_{};
	std::vector<std::pair<uint16_t, std::string>> biome_options_;
	bool biome_registry_loaded_ = false;
	bool biome_registry_load_failed_ = false;
};

} // namespace studio

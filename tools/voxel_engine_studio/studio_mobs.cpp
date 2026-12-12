#include "studio_mobs.h"
#include "world/biome_registry.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

namespace fs = std::filesystem;

namespace studio {
namespace {

std::string lower(std::string value) {
	std::transform(value.begin(), value.end(), value.begin(),
				   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return value;
}

std::string display_name(const StudioMob& mob) {
	if (mob.data.is_object() && mob.data.contains("display_name") && mob.data["display_name"].is_string())
		return mob.data["display_name"].get<std::string>();
	return mob.id;
}

std::string category(const StudioMob& mob) {
	if (mob.data.is_object() && mob.data.contains("category") && mob.data["category"].is_string())
		return mob.data["category"].get<std::string>();
	return "invalid";
}

void merge_defaults(MobJson& data, const MobJson& defaults) {
	if (!data.is_object() || !defaults.is_object()) return;
	for (auto it = defaults.begin(); it != defaults.end(); ++it) {
		if (!data.contains(it.key())) data[it.key()] = it.value();
		else if (data[it.key()].is_object() && it.value().is_object()) merge_defaults(data[it.key()], it.value());
	}
}

bool has_compatible_types(const MobJson& value, const MobJson& defaults, const std::string& path, std::string& error) {
	if (defaults.is_object()) {
		if (!value.is_object()) { error = path + " deve ser um objeto"; return false; }
		for (auto it = defaults.begin(); it != defaults.end(); ++it) {
			if (value.contains(it.key()) && !has_compatible_types(value[it.key()], it.value(), path + "." + it.key(), error)) return false;
		}
		return true;
	}
	if (defaults.is_array()) {
		if (!value.is_array()) { error = path + " deve ser uma lista"; return false; }
		if (!defaults.empty()) {
			for (size_t i = 0; i < value.size(); ++i) {
				if (!has_compatible_types(value[i], defaults.front(), path + "[" + std::to_string(i) + "]", error)) return false;
			}
		}
		return true;
	}
	if (defaults.is_number()) {
		if (!value.is_number()) { error = path + " deve ser numerico"; return false; }
	} else if (defaults.is_string() && !value.is_string()) {
		error = path + " deve ser texto"; return false;
	} else if (defaults.is_boolean() && !value.is_boolean()) {
		error = path + " deve ser booleano"; return false;
	}
	return true;
}

MobJson& nested(MobJson& object, const char* key) {
	if (!object.contains(key) || !object[key].is_object()) object[key] = MobJson::object();
	return object[key];
}

bool json_number(const MobJson& object, const char* key, double& out) {
	if (!object.is_object() || !object.contains(key) || !object[key].is_number()) return false;
	out = object[key].get<double>();
	return std::isfinite(out);
}

bool path_is_inside(const fs::path& root, const fs::path& child) {
	const fs::path normalized_root = root.lexically_normal();
	const fs::path normalized_child = child.lexically_normal();
	auto root_it = normalized_root.begin();
	auto child_it = normalized_child.begin();
	for (; root_it != normalized_root.end(); ++root_it, ++child_it) {
		if (child_it == normalized_child.end() || *root_it != *child_it) return false;
	}
	return child_it != normalized_child.end();
}

std::string path_to_utf8(const fs::path& path) {
	const std::u8string encoded = path.generic_u8string();
	return std::string(encoded.begin(), encoded.end());
}

bool copy_resource_tree(const fs::path& source, const fs::path& destination, std::error_code& ec) {
	fs::create_directories(destination, ec);
	if (ec) return false;
	for (fs::recursive_directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec)) {
		const fs::file_status status = it->symlink_status(ec);
		if (ec) return false;
		if (fs::is_symlink(status)) {
			ec = std::make_error_code(std::errc::operation_not_permitted);
			return false;
		}
		const fs::path target = destination / it->path().lexically_relative(source);
		if (fs::is_directory(status)) fs::create_directories(target, ec);
		else if (fs::is_regular_file(status)) fs::copy_file(it->path(), target, fs::copy_options::none, ec);
		else ec = std::make_error_code(std::errc::operation_not_supported);
		if (ec) return false;
	}
	return !ec;
}

void rewrite_audio_paths(MobJson& value, const std::string& old_prefix, const std::string& new_prefix) {
	if (value.is_string()) {
		std::string path = value.get<std::string>();
		if (path.starts_with(old_prefix)) value = new_prefix + path.substr(old_prefix.size());
	} else if (value.is_array()) {
		for (auto& child : value) rewrite_audio_paths(child, old_prefix, new_prefix);
	} else if (value.is_object()) {
		for (auto it = value.begin(); it != value.end(); ++it) rewrite_audio_paths(it.value(), old_prefix, new_prefix);
	}
}

bool references_audio_path(const MobJson& value, const std::string& prefix) {
	if (value.is_string()) return value.get<std::string>().starts_with(prefix);
	if (value.is_array()) return std::any_of(value.begin(), value.end(), [&](const MobJson& child) { return references_audio_path(child, prefix); });
	if (value.is_object()) {
		for (auto it = value.begin(); it != value.end(); ++it) {
			if (references_audio_path(it.value(), prefix)) return true;
		}
	}
	return false;
}

fs::path choose_wav_file() {
#ifdef _WIN32
	wchar_t file_name[32768] = {};
	OPENFILENAMEW dialog{};
	dialog.lStructSize = sizeof(dialog);
	dialog.lpstrFile = file_name;
	dialog.lpstrTitle = L"Select mob sound WAV";
	dialog.nMaxFile = static_cast<DWORD>(sizeof(file_name) / sizeof(file_name[0]));
	dialog.lpstrFilter = L"WAV audio (*.wav)\0*.wav\0All files (*.*)\0*.*\0";
	dialog.nFilterIndex = 1;
	dialog.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
	if (!GetOpenFileNameW(&dialog)) return {};
	return fs::path(file_name);
#else
	return {};
#endif
}

} // namespace

MobJson MobDataStore::make_default(const std::string& id) {
	return MobJson{
		{"schema_version", 1},
		{"id", id},
		{"display_name", id},
		{"description", ""},
		{"category", "custom"},
		{"family", ""},
		{"tags", MobJson::array()},
		{"enabled", true},
		{"attributes", {
			{"health", {{"max", 10.0}, {"initial", 10.0}, {"regeneration", 0.0}, {"regeneration_interval", 1.0}}},
			{"resistances", {{"damage", 0.0}, {"fire", 0.0}, {"explosion", 0.0}, {"fall", 0.0}, {"knockback", 0.0}, {"immunities", MobJson::array()}}},
			{"experience", 0}, {"size_multiplier", 1.0}, {"mass", 1.0}, {"aggression", 0.0}
		}},
		{"physics", {
			{"hitbox", {{"width", 0.9}, {"height", 0.9}, {"depth", 0.9}, {"offset", {0.0, 0.0, 0.0}}}},
			{"gravity", 1.0}, {"push_resistance", 0.0}, {"pushable", true},
			{"block_collision", true}, {"entity_collision", true}, {"step_height", 0.5},
			{"water_collision", false}, {"lava_collision", false}
		}},
		{"movement", {
			{"walk_speed", 1.0}, {"run_speed", 2.0}, {"chase_speed", 2.0}, {"rotation_speed", 180.0},
			{"jump_force", 7.2}, {"jump_height", 1.0}, {"acceleration", 1.0}, {"deceleration", 1.0},
			{"air_control", 0.2}, {"can_walk", true}, {"can_run", true}, {"can_jump", false}, {"can_swim", false},
			{"can_fly", false}, {"can_climb", false}, {"can_float", false}
		}},
		{"combat", {
			{"can_attack", false}, {"can_receive_damage", true}, {"base_damage", 2.0}, {"attack_range", 1.5},
			{"attack_interval", 1.0}, {"windup", 0.2}, {"recovery", 0.4}, {"attack_type", "melee"},
			{"target_detection_range", 12.0}, {"attack_chance", 1.0}, {"damage_received_multiplier", 1.0},
			{"damage_immunities", MobJson::array()}
		}},
		{"ai", {
			{"behaviors", MobJson::array({
				MobJson{{"type", "wander"}, {"enabled", true}, {"priority", 1}, {"speed", 1.0},
						{"activation_distance", 0.0}, {"interrupt_distance", 0.0}, {"max_duration", 0.0},
						{"conditions", MobJson{{"operator", "AND"}, {"rules", MobJson::array()}}}},
				MobJson{{"type", "panic"}, {"enabled", true}, {"priority", 3}, {"speed", 1.0}},
				MobJson{{"type", "chase_target"}, {"enabled", true}, {"priority", 3}, {"speed", 1.0}},
				MobJson{{"type", "attack_target"}, {"enabled", true}, {"priority", 3}, {"speed", 1.0}},
				MobJson{{"type", "idle"}, {"enabled", true}, {"priority", 0}, {"speed", 1.0},
						{"activation_distance", 0.0}, {"interrupt_distance", 0.0}, {"max_duration", 0.0},
						{"conditions", MobJson{{"operator", "AND"}, {"rules", MobJson::array()}}}}
			})},
			{"perception", {{"vision_radius", 16.0}, {"field_of_view_degrees", 120.0}, {"hearing_radius", 8.0},
							{"aggression_distance", 8.0}, {"target_memory_seconds", 10.0},
							{"requires_line_of_sight", true}, {"detect_players", true},
							{"detect_entities", true}, {"detect_sounds", false}, {"detect_damage", true},
							{"see_in_dark", false}}}
		}},
		{"spawn", {
			{"natural", {{"enabled", false}, {"chance", 0.1}, {"group_min", 1}, {"group_max", 4},
						 {"attempt_interval_seconds", 10.0}, {"population_limit", 16},
						 {"min_player_distance", 24.0}, {"max_player_distance", 96.0}}},
			{"biomes", MobJson::array()}, {"altitude", {{"min", 0}, {"max", 255}, {"allow_caves", false}, {"surface", true}}},
			{"time_of_day", MobJson::array({"any"})}, {"light", {{"min", 0}, {"max", 15}}},
			{"surface", {{"allowed_blocks", MobJson::array()}, {"forbidden_blocks", MobJson::array()},
						  {"solid_required", true}, {"free_space_above", true}, {"allow_water", false}, {"allow_lava", false}}},
			{"conditions", MobJson{{"operator", "AND"}, {"rules", MobJson::array()}}}
		}},
		{"drops", {{"tables", MobJson::array({MobJson{{"name", "default"}, {"entries", MobJson::array()}}})},
					{"experience", 0}}},
		{"interaction", {{"tameable", false}, {"taming_items", MobJson::array()}, {"feedable", false},
						  {"favorite_foods", MobJson::array()}, {"breedable", false}, {"breeding_items", MobJson::array()},
						  {"mountable", false}, {"leashable", false}, {"custom_name", true},
						  {"interaction_distance", 3.0}, {"tradeable", false}}},
		{"reproduction", {{"enabled", false}, {"initial_age_seconds", 0.0}, {"growth_seconds", 1200.0},
						   {"child_scale", 0.5}, {"breeding_cooldown_seconds", 300.0},
						   {"gestation_seconds", 0.0}, {"offspring_min", 1}, {"offspring_max", 1},
						   {"inheritable_attributes", MobJson::array()}, {"child_behaviors", MobJson::array()}}},
		{"environment", {{"breathing", "air"}, {"max_submerged_seconds", 15.0}, {"max_air_seconds", 15.0}, {"drowning_damage", 2.0},
						  {"fire_resistant", false}, {"lava_resistant", false}, {"fall_damage_multiplier", 1.0},
						  {"preferred_temperature", 0.5}, {"preferred_biomes", MobJson::array()},
						  {"survives_water", false}, {"survives_lava", false}, {"requires_food", false}}},
		{"model", {{"format", "builtin"}, {"builtin_type", ""}, {"file", ""}, {"texture", ""}}},
		{"animations", {{"clips", MobJson::array()}}},
		{"sounds", {{"ambient_settings", {{"volume", 0.55}, {"audibility_distance", 18.0},
										{"interval_min_seconds", 7.0}, {"interval_max_seconds", 17.0}, {"chance", 1.0}}}}},
		{"persistence", {{"persistent", true}, {"despawn_enabled", true}, {"despawn_distance", 96.0},
						  {"max_lifetime_seconds", 0.0}, {"population_limit", 16}, {"save_ai_state", true},
						  {"save_health", true}, {"save_inventory", false}, {"save_transform", true},
						  {"save_growth_state", true}}}
	};
}

bool MobDataStore::valid_id(const std::string& id) {
	if (id.empty() || id == "." || id == "..") return false;
	return std::all_of(id.begin(), id.end(), [](unsigned char ch) {
		return std::isalnum(ch) || ch == '_' || ch == '-';
	});
}

bool MobDataStore::load(const std::string& assets_dir, std::string& out_error) {
	const fs::path root = fs::path(assets_dir) / "data" / "mobs";
	std::error_code ec;
	fs::create_directories(root, ec);
	if (ec) {
		out_error = "Nao foi possivel criar o diretorio de mobs: " + ec.message();
		return false;
	}

	std::vector<StudioMob> loaded;
	for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
		if (!it->is_directory(ec) || ec) continue;
		const fs::path file = it->path() / "mob.json";
		if (!fs::is_regular_file(file, ec) || ec) { ec.clear(); continue; }

		StudioMob mob;
		mob.file_path = file.string();
		mob.id = it->path().filename().string();
		std::ifstream stream(file);
		if (!stream) {
			mob.valid = false;
			mob.load_error = "Nao foi possivel abrir mob.json";
		} else {
			try {
				stream >> mob.data;
				if (!mob.data.is_object()) {
					mob.valid = false;
					mob.load_error = "O documento JSON raiz deve ser um objeto";
				} else {
					if (mob.data.contains("id") && mob.data["id"].is_string()) mob.id = mob.data["id"].get<std::string>();
					merge_defaults(mob.data, make_default(mob.id));
					const auto validation = validate_definition(mob);
					if (!validation.ok) mob.load_error = validation.errors.front();
				}
			} catch (const std::exception& ex) {
				mob.valid = false;
				mob.load_error = std::string("JSON invalido: ") + ex.what();
			}
		}
		loaded.push_back(std::move(mob));
	}
	if (ec) {
		out_error = "Falha ao listar entidades em " + root.string() + ": " + ec.message();
		return false;
	}

	std::sort(loaded.begin(), loaded.end(), [](const StudioMob& a, const StudioMob& b) { return a.id < b.id; });
	root_dir_ = root.string();
	mobs_ = std::move(loaded);
	pending_deletions_.clear();
	pending_audio_deletions_.clear();
	pending_texture_deletions_.clear();
	dirty_ = false;
	out_error.clear();
	return true;
}

ValidationResult MobDataStore::validate_definition(const StudioMob& mob) {
	ValidationResult result;
	if (!mob.data.is_object()) {
		result.errors.push_back("Configuracao JSON nao e um objeto");
		result.ok = false;
		return result;
	}
	std::string type_error;
	if (!has_compatible_types(mob.data, make_default(mob.id), "mob", type_error)) {
		result.errors.push_back(type_error);
		return result;
	}
	const std::string id = mob.data.contains("id") && mob.data["id"].is_string()
		? mob.data["id"].get<std::string>() : std::string{};
	if (!valid_id(id)) result.errors.push_back("ID deve conter apenas letras, numeros, '_' ou '-'");
	if (!mob.data.contains("display_name") || !mob.data["display_name"].is_string() || mob.data["display_name"].get<std::string>().empty())
		result.errors.push_back("Nome de exibicao ausente");
	if (!mob.data.contains("category") || !mob.data["category"].is_string() || mob.data["category"].get<std::string>().empty())
		result.errors.push_back("Categoria ausente");
	const auto model = mob.data.value("model", MobJson::object());
	const std::string model_format = model.value("format", std::string{});
	const std::string builtin_name = model.value("builtin_type", std::string{});
	vox::EntityModelType model_type = vox::EntityModelType::PIG;
	bool model_type_valid = true;
	if (builtin_name == "cow") model_type = vox::EntityModelType::COW;
	else if (builtin_name == "sheep") model_type = vox::EntityModelType::SHEEP;
	else if (builtin_name == "spider") model_type = vox::EntityModelType::SPIDER;
	else if (builtin_name == "skeleton") model_type = vox::EntityModelType::SKELETON;
	else if (builtin_name != "pig") model_type_valid = false;
	if (model_format != "builtin" && model_format != "cubes_v1")
		result.errors.push_back("Formato de modelo deve ser builtin ou cubes_v1");
	if (!model_type_valid) result.errors.push_back("Tipo de entidade do modelo deve ser pig, cow, sheep, spider ou skeleton");
	if (model_format == "cubes_v1" && model_type_valid) {
		vox::EntityModelMesh mesh;
		std::string model_error;
		if (!vox::build_cuboid_entity_model_from_json(model_type, model, mesh, model_error, false))
			result.errors.push_back("Modelo de cubos invalido: " + model_error);
	}

	const auto animations = mob.data.value("animations", MobJson::object());
	if (animations.contains("clips")) {
		if (!animations["clips"].is_array() || animations["clips"].size() > 64) {
			result.errors.push_back("Clips de animacao devem ser um array com ate 64 entradas");
		} else {
			static const std::set<std::string> interpolation_types{"linear", "ease_in", "ease_out", "ease_in_out", "step"};
			for (size_t clip_index = 0; clip_index < animations["clips"].size(); ++clip_index) {
				const auto& clip = animations["clips"][clip_index];
				const std::string prefix = "animations.clips[" + std::to_string(clip_index) + "]";
				if (!clip.is_object()) {
					result.errors.push_back("Clip de animacao invalido em " + prefix);
					continue;
				}
				if (!clip.contains("name") || !clip["name"].is_string() || clip["name"].get<std::string>().empty()) {
					result.errors.push_back("Nome de clip ausente em " + prefix);
				}
				int64_t fps = 0;
				int64_t duration_frames = 20;
				if (!clip.contains("fps") || !clip["fps"].is_number_integer()) {
					result.errors.push_back("FPS do clip deve estar entre 1 e 120 em " + prefix);
				} else {
					fps = clip["fps"].get<int64_t>();
					if (fps < 1 || fps > 120) result.errors.push_back("FPS do clip deve estar entre 1 e 120 em " + prefix);
				}
				if (clip.contains("duration_frames")) {
					if (!clip["duration_frames"].is_number_integer()) {
						result.errors.push_back("Duracao do clip deve estar entre 1 e 10000 frames em " + prefix);
					} else {
						duration_frames = clip["duration_frames"].get<int64_t>();
						if (duration_frames < 1 || duration_frames > 10000)
							result.errors.push_back("Duracao do clip deve estar entre 1 e 10000 frames em " + prefix);
					}
				}
				if (clip.contains("loop") && !clip["loop"].is_boolean()) {
					result.errors.push_back("Loop do clip deve ser booleano em " + prefix);
				}
				if (clip.contains("interpolation") && (!clip["interpolation"].is_string() ||
					!interpolation_types.contains(clip["interpolation"].get<std::string>()))) {
					result.errors.push_back("Interpolacao invalida em " + prefix);
				}
				if (!clip.contains("keyframes") || !clip["keyframes"].is_array() || clip["keyframes"].size() > 1024) {
					result.errors.push_back("Keyframes devem ser um array com ate 1024 entradas em " + prefix);
					continue;
				}
				std::set<std::pair<std::string, int64_t>> frame_keys;
				for (size_t key_index = 0; key_index < clip["keyframes"].size(); ++key_index) {
					const auto& key = clip["keyframes"][key_index];
					const std::string key_prefix = prefix + ".keyframes[" + std::to_string(key_index) + "]";
					if (!key.is_object() || !key.contains("part") || !key["part"].is_string() || key["part"].get<std::string>().empty() ||
						!key.contains("frame") || !key["frame"].is_number_integer()) {
						result.errors.push_back("Keyframe requer nome de parte e frame inteiro em " + key_prefix);
						continue;
					}
					const int64_t frame = key["frame"].get<int64_t>();
					if (frame < 0 || frame > duration_frames) result.errors.push_back("Frame de keyframe fora da duracao em " + key_prefix);
					if (!frame_keys.emplace(key["part"].get<std::string>(), frame).second)
						result.errors.push_back("Keyframes duplicados para a mesma parte e frame em " + key_prefix);
					if (key.contains("interpolation") && (!key["interpolation"].is_string() ||
						!interpolation_types.contains(key["interpolation"].get<std::string>()))) {
						result.errors.push_back("Interpolacao invalida em " + key_prefix);
					}
					for (const char* transform : {"position", "rotation", "scale"}) {
						if (!key.contains(transform) || !key[transform].is_array() || key[transform].size() != 3) {
							result.errors.push_back(std::string("Transformacao deve ser um vetor 3D em ") + key_prefix + "." + transform);
							continue;
						}
						for (const auto& component : key[transform]) {
							const std::string transform_name(transform);
							const double minimum = transform_name == "scale" ? 0.01 : (transform_name == "rotation" ? -6.28 : -256.0);
							const double maximum = transform_name == "scale" ? 16.0 : (transform_name == "rotation" ? 6.28 : 256.0);
							if (!component.is_number() || !std::isfinite(component.get<double>()) ||
								component.get<double>() < minimum || component.get<double>() > maximum) {
							result.errors.push_back(std::string("Componente de transformacao fora do limite em ") + key_prefix + "." + transform);
							break;
						}
						}
					}
				}
			}
		}
	}

	const auto attributes = mob.data.value("attributes", MobJson::object());
	const auto health = attributes.value("health", MobJson::object());
	double experience = 0.0;
	if (!json_number(attributes, "experience", experience) || experience < 0.0 || experience > 10000.0 || std::floor(experience) != experience)
		result.errors.push_back("Experiencia deve ser um inteiro entre zero e 10000");
	const auto drops = mob.data.value("drops", MobJson::object());
	if (drops.contains("experience")) {
		double drops_experience = 0.0;
		if (!json_number(drops, "experience", drops_experience) || drops_experience < 0.0 || drops_experience > 10000.0 || std::floor(drops_experience) != drops_experience)
			result.errors.push_back("Experiencia dos drops deve ser um inteiro entre zero e 10000");
	}
	double max_health = 0.0, initial_health = 0.0;
	if (!json_number(health, "max", max_health) || max_health <= 0.0)
		result.errors.push_back("Vida maxima deve ser maior que zero");
	if (!json_number(health, "initial", initial_health) || initial_health < 0.0 || initial_health > max_health)
		result.errors.push_back("Vida inicial deve estar entre zero e a vida maxima");

	const auto physics = mob.data.value("physics", MobJson::object());
	const auto hitbox = physics.value("hitbox", MobJson::object());
	for (const char* key : {"width", "height", "depth"}) {
		double dimension = 0.0;
		if (!json_number(hitbox, key, dimension) || dimension <= 0.0 || dimension > 64.0)
			result.errors.push_back(std::string("Dimensao de hitbox invalida: ") + key);
	}
	const auto movement = mob.data.value("movement", MobJson::object());
	double jump_force = 0.0;
	if (!json_number(movement, "jump_force", jump_force) || jump_force < 0.0 || jump_force > 20.0)
		result.errors.push_back("Forca de salto deve estar entre zero e 20");
	const auto combat = mob.data.value("combat", MobJson::object());
	for (const char* key : {"windup", "recovery"}) {
		double duration = 0.0;
		if (!json_number(combat, key, duration) || duration < 0.0 || duration > 30.0)
			result.errors.push_back(std::string("Duracao de combate invalida: ") + key);
	}
	const auto environment = mob.data.value("environment", MobJson::object());
	if (!environment.contains("breathing") || !environment["breathing"].is_string() ||
		(environment["breathing"] != "air" && environment["breathing"] != "water" && environment["breathing"] != "none"))
		result.errors.push_back("Tipo de respiracao invalido");
	double max_submerged_seconds = 0.0, max_air_seconds = 0.0, drowning_damage = 0.0;
	if (!json_number(environment, "max_submerged_seconds", max_submerged_seconds) || max_submerged_seconds < 0.0 || max_submerged_seconds > 3600.0)
		result.errors.push_back("Tempo submerso deve estar entre zero e 3600 segundos");
	if (!json_number(environment, "max_air_seconds", max_air_seconds) || max_air_seconds < 0.0 || max_air_seconds > 3600.0)
		result.errors.push_back("Tempo fora d'agua deve estar entre zero e 3600 segundos");
	if (!json_number(environment, "drowning_damage", drowning_damage) || drowning_damage < 0.0 || drowning_damage > 100.0)
		result.errors.push_back("Dano de afogamento deve estar entre zero e 100");
	double fall_damage_multiplier = 0.0;
	if (!json_number(environment, "fall_damage_multiplier", fall_damage_multiplier) || fall_damage_multiplier < 0.0 || fall_damage_multiplier > 10.0)
		result.errors.push_back("Multiplicador de dano de queda deve estar entre zero e 10");
	for (const char* key : {"survives_water", "lava_resistant", "survives_lava"}) {
		if (!environment.contains(key) || !environment[key].is_boolean())
			result.errors.push_back(std::string("Configuracao ambiental invalida: ") + key);
	}
	const auto persistence = mob.data.value("persistence", MobJson::object());
	for (const char* key : {"persistent", "despawn_enabled", "save_ai_state"}) {
		if (!persistence.contains(key) || !persistence[key].is_boolean())
			result.errors.push_back(std::string("Configuracao de persistencia invalida: ") + key);
	}
	double despawn_distance = 0.0, max_lifetime_seconds = 0.0;
	if (!json_number(persistence, "despawn_distance", despawn_distance) || despawn_distance < 0.0 || despawn_distance > 4096.0)
		result.errors.push_back("Distancia de despawn deve estar entre zero e 4096");
	if (!json_number(persistence, "max_lifetime_seconds", max_lifetime_seconds) || max_lifetime_seconds < 0.0 || max_lifetime_seconds > 604800.0)
		result.errors.push_back("Vida maxima deve estar entre zero e 604800 segundos");
	const MobJson offset = hitbox.value("offset", MobJson::array({0.0, 0.0, 0.0}));
	if (!offset.is_array() || offset.size() != 3) {
		result.errors.push_back("Offset da hitbox deve conter tres componentes");
	} else {
		for (const auto& component : offset) {
			if (!component.is_number() || !std::isfinite(component.get<double>()) ||
				component.get<double>() < -64.0 || component.get<double>() > 64.0) {
				result.errors.push_back("Componentes do offset da hitbox devem estar entre -64 e 64");
				break;
			}
		}
	}

	const auto ai = mob.data.value("ai", MobJson::object());
	const auto perception = ai.value("perception", MobJson::object());
	double target_memory_seconds = 0.0;
	if (!json_number(perception, "target_memory_seconds", target_memory_seconds) || target_memory_seconds < 0.0 || target_memory_seconds > 3600.0)
		result.errors.push_back("Memoria de alvo deve estar entre zero e 3600 segundos");
	std::function<bool(const MobJson&, int)> valid_condition;
	valid_condition = [&](const MobJson& condition, int depth) {
		if (!condition.is_object() || depth > 8) return false;
		if (condition.contains("operator")) {
			if (!condition["operator"].is_string()) return false;
			const std::string operation = condition["operator"].get<std::string>();
			if ((operation != "AND" && operation != "OR" && operation != "NOT") || !condition.contains("rules") ||
				!condition["rules"].is_array() || condition["rules"].size() > 64) return false;
			return std::all_of(condition["rules"].begin(), condition["rules"].end(), [&](const MobJson& child) {
				return valid_condition(child, depth + 1);
			});
		}
		if (!condition.contains("type") || !condition["type"].is_string() || condition["type"].get<std::string>().empty()) return false;
		if (condition.contains("value")) {
			double value = 0.0;
			const bool health_condition = condition["type"] == "health_below" || condition["type"] == "health_above";
			if (!json_number(condition, "value", value) || value < 0.0 || value > (health_condition ? 1.0 : 4096.0)) return false;
		}
		return true;
	};
	if (ai.contains("behaviors")) {
		if (!ai["behaviors"].is_array()) {
			result.errors.push_back("Lista de comportamentos deve ser um array");
		} else {
			for (size_t index = 0; index < ai["behaviors"].size(); ++index) {
				const auto& behavior = ai["behaviors"][index];
				const std::string prefix = "ai.behaviors[" + std::to_string(index) + "]";
				if (!behavior.is_object()) {
					result.errors.push_back("Comportamento invalido em " + prefix);
					continue;
				}
				if (!behavior.contains("type") || !behavior["type"].is_string() || behavior["type"].get<std::string>().empty())
					result.errors.push_back("Tipo de comportamento ausente em " + prefix);
				if (behavior.contains("enabled") && !behavior["enabled"].is_boolean())
					result.errors.push_back("Estado enabled invalido em " + prefix);
				double priority = 0.0, speed = 1.0;
				if (behavior.contains("priority") && (!json_number(behavior, "priority", priority) || priority < 0.0 || priority > 100.0 || std::floor(priority) != priority))
					result.errors.push_back("Prioridade invalida em " + prefix);
				if (behavior.contains("speed") && (!json_number(behavior, "speed", speed) || speed < 0.0 || speed > 10.0))
					result.errors.push_back("Multiplicador de velocidade invalido em " + prefix);
				for (const char* key : {"activation_distance", "interrupt_distance"}) {
					double distance = 0.0;
					if (behavior.contains(key) && (!json_number(behavior, key, distance) || distance < 0.0 || distance > 4096.0))
						result.errors.push_back("Distancia invalida em " + prefix + "." + key);
				}
				double max_duration = 0.0;
				if (behavior.contains("max_duration") && (!json_number(behavior, "max_duration", max_duration) || max_duration < 0.0 || max_duration > 3600.0))
					result.errors.push_back("Duracao invalida em " + prefix);
				if (behavior.contains("conditions") && !valid_condition(behavior["conditions"], 0))
					result.errors.push_back("Condicoes invalidas em " + prefix);
			}
		}
	}
	if (!mob.data.contains("ai") || !mob.data["ai"].is_object()) result.errors.push_back("Secao ai ausente ou invalida");
	if (!mob.data.contains("spawn") || !mob.data["spawn"].is_object()) result.errors.push_back("Secao spawn ausente ou invalida");
	result.ok = result.errors.empty();
	return result;
}

ValidationResult MobDataStore::validate() const {
	ValidationResult result;
	std::set<std::string> ids;
	for (const auto& mob : mobs_) {
		const std::string config_id = mob.data.is_object() && mob.data.contains("id") && mob.data["id"].is_string()
			? mob.data["id"].get<std::string>() : mob.id;
		if (!ids.insert(lower(config_id)).second) result.errors.push_back("ID duplicado: " + config_id);
		if (!mob.valid) result.errors.push_back(mob.id + ": " + mob.load_error);
		else {
			auto validation = validate_definition(mob);
			for (const auto& error : validation.errors) result.errors.push_back(mob.id + ": " + error);
		}
	}
	result.ok = result.errors.empty();
	return result;
}

StudioMob* MobDataStore::find(const std::string& id) {
	auto it = std::find_if(mobs_.begin(), mobs_.end(), [&](const StudioMob& mob) { return mob.id == id; });
	return it == mobs_.end() ? nullptr : &*it;
}

const StudioMob* MobDataStore::find(const std::string& id) const {
	auto it = std::find_if(mobs_.begin(), mobs_.end(), [&](const StudioMob& mob) { return mob.id == id; });
	return it == mobs_.end() ? nullptr : &*it;
}

bool MobDataStore::create(const std::string& requested_id, std::string& out_error) {
	if (!valid_id(requested_id)) {
		out_error = "ID invalido. Use letras, numeros, '_' ou '-'.";
		return false;
	}
	const fs::path entity_directory = fs::path(root_dir_) / requested_id;
	const fs::path assets_root = fs::path(root_dir_).parent_path().parent_path();
	const fs::path audio_directory = assets_root / "audio" / "mobs" / requested_id;
	const fs::path texture_directory = assets_root / "textures" / "entities" / "mobs" / requested_id;
	if (find(requested_id) || fs::exists(entity_directory) || fs::exists(audio_directory) || fs::exists(texture_directory)) {
		out_error = "Ja existe uma entidade ou pasta de recursos com o ID '" + requested_id + "'.";
		return false;
	}
	StudioMob mob;
	mob.id = requested_id;
	mob.data = make_default(requested_id);
	mob.dirty = true;
	mobs_.push_back(std::move(mob));
	dirty_ = true;
	out_error.clear();
	return true;
}

bool MobDataStore::duplicate(const std::string& source_id, const std::string& new_id, std::string& out_error) {
	const StudioMob* source = find(source_id);
	if (!source || !source->valid) {
		out_error = "A entidade selecionada nao pode ser duplicada porque sua configuracao e invalida.";
		return false;
	}
	if (!valid_id(new_id)) {
		out_error = "ID invalido. Use letras, numeros, '_' ou '-'.";
		return false;
	}
	const fs::path entity_directory = fs::path(root_dir_) / new_id;
	const fs::path assets_root = fs::path(root_dir_).parent_path().parent_path();
	const fs::path audio_root = assets_root / "audio" / "mobs";
	const fs::path source_audio = audio_root / source_id;
	const fs::path destination_audio = audio_root / new_id;
	const fs::path texture_root = assets_root / "textures" / "entities" / "mobs";
	const fs::path source_texture = texture_root / source_id;
	const fs::path destination_texture = texture_root / new_id;
	std::error_code ec;
	if (find(new_id) || fs::exists(entity_directory, ec) || ec || fs::exists(destination_audio, ec) || ec ||
		fs::exists(destination_texture, ec) || ec) {
		out_error = "Ja existe uma entidade ou pasta de recursos com o ID '" + new_id + "'.";
		return false;
	}
	const bool has_audio = fs::exists(source_audio, ec);
	if (ec || (has_audio && !fs::is_directory(source_audio, ec)) || ec) {
		out_error = "Nao foi possivel verificar os audios do mob original: " + ec.message();
		return false;
	}
	if (has_audio && !copy_resource_tree(source_audio, destination_audio, ec)) {
		std::error_code cleanup_error;
		fs::remove_all(destination_audio, cleanup_error);
		out_error = "Nao foi possivel copiar os audios do mob: " + ec.message();
		return false;
	}
	const bool has_texture = fs::exists(source_texture, ec);
	if (ec || (has_texture && !fs::is_directory(source_texture, ec)) || ec) {
		std::error_code cleanup_error;
		if (has_audio) fs::remove_all(destination_audio, cleanup_error);
		out_error = "Nao foi possivel verificar as texturas do mob original: " + ec.message();
		return false;
	}
	if (has_texture && !copy_resource_tree(source_texture, destination_texture, ec)) {
		std::error_code cleanup_error;
		fs::remove_all(destination_texture, cleanup_error);
		if (has_audio) fs::remove_all(destination_audio, cleanup_error);
		out_error = "Nao foi possivel copiar as texturas do mob: " + ec.message();
		return false;
	}
	StudioMob copy = *source;
	copy.id = new_id;
	copy.file_path.clear();
	copy.data["id"] = new_id;
	copy.data["display_name"] = display_name(copy) + " Copy";
	if (has_audio && copy.data.contains("sounds")) {
		rewrite_audio_paths(copy.data["sounds"], "audio/mobs/" + source_id + "/", "audio/mobs/" + new_id + "/");
	}
	if (copy.data.contains("model"))
		rewrite_audio_paths(copy.data["model"], "textures/entities/mobs/" + source_id + "/", "textures/entities/mobs/" + new_id + "/");
	copy.dirty = true;
	mobs_.push_back(std::move(copy));
	dirty_ = true;
	out_error.clear();
	return true;
}

bool MobDataStore::erase(const std::string& id, std::string& out_error) {
	auto it = std::find_if(mobs_.begin(), mobs_.end(), [&](const StudioMob& mob) { return mob.id == id; });
	if (it == mobs_.end()) {
		out_error = "A entidade selecionada nao foi encontrada.";
		return false;
	}
	if (!it->file_path.empty()) pending_deletions_.push_back(it->file_path);
	pending_audio_deletions_.push_back(id);
	pending_texture_deletions_.push_back(id);
	mobs_.erase(it);
	dirty_ = true;
	out_error.clear();
	return true;
}

bool MobDataStore::write_atomic(const std::string& path, const std::string& contents, std::string& out_error) {
	const fs::path target(path);
	std::error_code ec;
	fs::create_directories(target.parent_path(), ec);
	if (ec) {
		out_error = "Nao foi possivel criar o diretorio " + target.parent_path().string() + ": " + ec.message();
		return false;
	}
	const fs::path temporary = target.parent_path() / (target.filename().string() + ".tmp");
	{
		std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
		if (!stream || !(stream << contents) || !stream.flush()) {
			out_error = "Falha ao escrever arquivo temporario " + temporary.string();
			return false;
		}
	}
#ifdef _WIN32
	if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		const DWORD error = GetLastError();
		fs::remove(temporary, ec);
		out_error = "Falha ao substituir " + target.string() + " (erro Win32 " + std::to_string(error) + ")";
		return false;
	}
#else
	fs::rename(temporary, target, ec);
	if (ec) {
		fs::remove(temporary);
		out_error = "Falha ao substituir " + target.string() + ": " + ec.message();
		return false;
	}
#endif
	return true;
}

bool MobDataStore::save(std::string& out_error) {
	std::set<std::string> ids;
	for (const auto& mob : mobs_) {
		if (!mob.valid) {
			if (mob.dirty) {
				out_error = mob.id + ": arquivo invalido nao sera sobrescrito";
				return false;
			}
			continue;
		}
		const std::string id = mob.data.contains("id") && mob.data["id"].is_string()
			? mob.data["id"].get<std::string>() : std::string{};
		if (!valid_id(id)) {
			out_error = mob.id + ": ID invalido";
			return false;
		}
		if (!ids.insert(lower(id)).second) {
			out_error = "ID duplicado: " + id;
			return false;
		}
		if (mob.dirty) {
			const auto validation = validate_definition(mob);
			if (!validation.ok) {
				out_error = id + ": " + validation.errors.front();
				return false;
			}
		}
	}

	for (auto& mob : mobs_) {
		if (!mob.dirty) continue;
		const std::string id = mob.data.at("id").get<std::string>();
		const fs::path destination = fs::path(root_dir_) / id / "mob.json";
		const bool same_directory = !mob.file_path.empty() &&
			fs::path(mob.file_path).parent_path() == destination.parent_path();
		if (!same_directory && fs::exists(destination.parent_path())) {
			out_error = "A pasta de destino ja existe e nao sera sobrescrita: " + destination.parent_path().string();
			return false;
		}
		const std::string content = mob.data.dump(2) + "\n";
		if (!write_atomic(destination.string(), content, out_error)) return false;
		if (!mob.file_path.empty() && fs::path(mob.file_path) != destination) {
			std::error_code ec;
			if (!fs::remove(mob.file_path, ec) && ec) {
				out_error = "Configuracao salva, mas o arquivo antigo nao foi removido: " + ec.message();
				return false;
			}
		}
		mob.id = id;
		mob.file_path = destination.string();
		mob.dirty = false;
	}

	for (const auto& path : pending_deletions_) {
		const fs::path file(path);
		const fs::path entity_dir = file.parent_path();
		if (file.filename() != "mob.json" || !path_is_inside(root_dir_, entity_dir)) {
			out_error = "Caminho de exclusao fora da pasta de entidades: " + path;
			return false;
		}
		std::error_code ec;
		fs::remove_all(entity_dir, ec);
		if (ec) {
			out_error = "Nao foi possivel excluir arquivos da entidade " + entity_dir.string() + ": " + ec.message();
			return false;
		}
	}

	const fs::path assets_root = fs::path(root_dir_).parent_path().parent_path();
	const fs::path audio_root = assets_root / "audio" / "mobs";
	for (const auto& id : pending_audio_deletions_) {
		if (!valid_id(id)) {
			out_error = "ID invalido no caminho de audio pendente: " + id;
			return false;
		}
		const std::string prefix = "audio/mobs/" + id + "/";
		const bool referenced = std::any_of(mobs_.begin(), mobs_.end(), [&](const StudioMob& mob) {
			return mob.data.contains("sounds") && references_audio_path(mob.data["sounds"], prefix);
		});
		if (referenced) continue;
		const fs::path audio_dir = audio_root / id;
		if (!path_is_inside(audio_root, audio_dir)) {
			out_error = "Caminho de audio fora da pasta gerenciada: " + audio_dir.string();
			return false;
		}
		std::error_code ec;
		fs::remove_all(audio_dir, ec);
		if (ec) {
			out_error = "Nao foi possivel excluir os audios da entidade " + id + ": " + ec.message();
			return false;
		}
	}

	const fs::path texture_root = assets_root / "textures" / "entities" / "mobs";
	for (const auto& id : pending_texture_deletions_) {
		if (!valid_id(id)) {
			out_error = "ID invalido no caminho de textura pendente: " + id;
			return false;
		}
		const std::string prefix = "textures/entities/mobs/" + id + "/";
		const bool referenced = std::any_of(mobs_.begin(), mobs_.end(), [&](const StudioMob& mob) {
			return mob.data.contains("model") && references_audio_path(mob.data["model"], prefix);
		});
		if (referenced) continue;
		const fs::path texture_dir = texture_root / id;
		if (!path_is_inside(texture_root, texture_dir)) {
			out_error = "Caminho de textura fora da pasta gerenciada: " + texture_dir.string();
			return false;
		}
		std::error_code ec;
		fs::remove_all(texture_dir, ec);
		if (ec) {
			out_error = "Nao foi possivel excluir texturas da entidade " + id + ": " + ec.message();
			return false;
		}
	}

	pending_deletions_.clear();
	pending_audio_deletions_.clear();
	pending_texture_deletions_.clear();
	dirty_ = false;
	out_error.clear();
	return true;
}

void MobsEditorPanel::draw(vox::Renderer& renderer, editor::ImmediateUI& ui, MobDataStore& mobs,
						   StudioDataStore& data, StudioPickers& pickers, const editor::UIInput& input,
								   const editor::Rect& area, const ToastFn& toast) {
						   const fs::path biome_path = fs::path(mobs.root_dir()).parent_path() / "biome_registry.json";
						   std::error_code biome_ec;
						   const auto biome_write_time = fs::last_write_time(biome_path, biome_ec);
						   const std::string biome_path_string = biome_path.string();
						   if (biome_path_string != biome_registry_path_ || !biome_registry_loaded_ || biome_ec || biome_write_time != biome_registry_write_time_) {
							   biome_registry_path_ = biome_path_string;
							   biome_registry_write_time_ = biome_write_time;
							   biome_options_.clear();
							   biome_registry_load_failed_ = biome_ec || !fs::is_regular_file(biome_path, biome_ec) || biome_ec;
							   if (!biome_registry_load_failed_) {
								   const auto registry = vox::BiomeRegistry::load(biome_path_string);
								   if (registry) {
									   for (const auto& biome : registry->biomes) biome_options_.emplace_back(biome.id, biome.name);
									   std::sort(biome_options_.begin(), biome_options_.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
								   } else biome_registry_load_failed_ = true;
							   }
							   biome_registry_loaded_ = true;
						   }
						   auto& entries = mobs.mobs();
	if (!selected_id_.empty() && !mobs.find(selected_id_)) selected_id_.clear();
	if (selected_id_.empty() && !entries.empty()) selected_id_ = entries.front().id;

	const float gap = 14.0f;
	const float list_w = std::clamp(area.w * 0.32f, 260.0f, 360.0f);
	const editor::Rect list_panel{area.x, area.y, list_w, area.h};
	const editor::Rect detail_panel{area.x + list_w + gap, area.y, area.w - list_w - gap, area.h};
	const float lx = list_panel.x + 12.0f;
	float ly = list_panel.y + 12.0f;
	const float lw = list_panel.w - 24.0f;

	renderer.draw_rect(list_panel.x, list_panel.y, list_panel.w, list_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
	renderer.draw_rect_outline(list_panel.x, list_panel.y, list_panel.w, list_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});
	renderer.draw_text(lx, ly, "MOBS (" + std::to_string(entries.size()) + ")", {0.90f, 0.95f, 1.0f, 1.0f}, 0.82f);
	ly += 28.0f;

	const float bw = (lw - 8.0f) / 3.0f;
	if (ui.button("+ New", {lx, ly, bw, 28.0f}, false, {0.16f, 0.58f, 0.36f, 0.96f}, 0.70f)) {
		std::string id = "custom_mob";
		int suffix = 1;
		while (mobs.find(id) || fs::exists(fs::path(mobs.root_dir()) / id)) id = "custom_mob_" + std::to_string(suffix++);
		std::string error;
		if (mobs.create(id, error)) {
			selected_id_ = id;
			toast("Mob criado. Salve para gravar mob.json.", {0.18f, 0.58f, 0.38f, 0.96f});
		} else toast(error, {0.78f, 0.24f, 0.24f, 0.96f});
	}
	if (ui.button("Duplicate", {lx + bw + 4.0f, ly, bw, 28.0f}, false, {0.22f, 0.48f, 0.78f, 0.96f}, 0.68f) && mobs.find(selected_id_)) {
		std::string id = selected_id_ + "_copy";
		int suffix = 2;
		while (mobs.find(id) || fs::exists(fs::path(mobs.root_dir()) / id)) id = selected_id_ + "_copy_" + std::to_string(suffix++);
		std::string error;
		if (mobs.duplicate(selected_id_, id, error)) {
			selected_id_ = id;
			toast("Copia da configuracao criada; referencias externas foram mantidas.", {0.22f, 0.50f, 0.78f, 0.96f});
		} else toast(error, {0.78f, 0.24f, 0.24f, 0.96f});
	}
	if (ui.button("Delete", {lx + (bw + 4.0f) * 2.0f, ly, bw, 28.0f}, false, {0.70f, 0.22f, 0.24f, 0.96f}, 0.68f) && mobs.find(selected_id_)) {
		const std::string deleting_id = selected_id_;
		pickers.open_confirm("Delete Mob", "Excluir '" + deleting_id + "' e os arquivos dentro de sua pasta?",
							 "Delete", {0.76f, 0.22f, 0.22f, 0.98f},
							 [this, &mobs, deleting_id, toast]() {
								 std::string error;
								 if (mobs.erase(deleting_id, error)) {
									 selected_id_.clear();
									 toast("Exclusao pendente; salve para confirmar no disco.", {0.72f, 0.34f, 0.22f, 0.96f});
								 } else toast(error, {0.78f, 0.24f, 0.24f, 0.96f});
							 });
	}
	ly += 34.0f;

	ui.text_field("mob_search", "Search", search_, lx, ly, lw, "Filtra enquanto voce digita por ID ou nome", true);
	static const std::vector<std::string> sort_options{"Name", "ID", "Category"};
	int sort_index = sort_by_ == "ID" ? 1 : sort_by_ == "Category" ? 2 : 0;
	if (ui.enum_row("Sort", sort_index, sort_options, lx, ly, lw)) sort_by_ = sort_options[size_t(sort_index)];
	std::vector<std::string> categories{"All categories"};
	for (const auto& mob : entries) {
		const std::string value = category(mob);
		if (std::find(categories.begin(), categories.end(), value) == categories.end()) categories.push_back(value);
	}
	const std::string filter_label = category_filter_.empty() ? "All categories" : category_filter_;
	int cat_index = 0;
	for (size_t i = 0; i < categories.size(); ++i) if (categories[i] == filter_label) cat_index = int(i);
	if (ui.enum_row("Category", cat_index, categories, lx, ly, lw))
		category_filter_ = cat_index == 0 ? std::string{} : categories[size_t(cat_index)];

	const editor::Rect list_view{lx, ly, lw, std::max(80.0f, list_panel.y + list_panel.h - ly - 12.0f)};
	if (list_view.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) list_scroll_ -= input.scroll_y * 40.0f;
	renderer.draw_rect(list_view.x, list_view.y, list_view.w, list_view.h, {0.045f, 0.060f, 0.090f, 0.92f});
	renderer.draw_rect_outline(list_view.x, list_view.y, list_view.w, list_view.h, 1.0f, {0.18f, 0.24f, 0.34f, 0.88f});
	std::vector<const StudioMob*> filtered;
	const std::string query = lower(search_);
	for (const auto& mob : entries) {
		if (!category_filter_.empty() && category(mob) != category_filter_) continue;
		if (!query.empty() && lower(mob.id).find(query) == std::string::npos &&
			lower(display_name(mob)).find(query) == std::string::npos) continue;
		filtered.push_back(&mob);
	}
	std::sort(filtered.begin(), filtered.end(), [&](const StudioMob* a, const StudioMob* b) {
		if (sort_by_ == "ID") return a->id < b->id;
		if (sort_by_ == "Category") return category(*a) == category(*b) ? a->id < b->id : category(*a) < category(*b);
		return lower(display_name(*a)) < lower(display_name(*b));
	});
	ui.push_clip(list_view);
	float iy = list_view.y + 6.0f - list_scroll_;
	for (const StudioMob* mob : filtered) {
		const editor::Rect row{list_view.x + 6.0f, iy, list_view.w - 22.0f, 48.0f};
		const bool selected = mob->id == selected_id_;
		const bool hovered = ui.is_hovered(row);
		const bool config_valid = mob->valid && MobDataStore::validate_definition(*mob).ok;
		if (ui.is_visible(row)) {
			renderer.draw_rect(row.x, row.y, row.w, row.h,
							   selected ? vox::Vec4(0.16f, 0.34f, 0.58f, 0.98f)
										: hovered ? vox::Vec4(0.13f, 0.18f, 0.26f, 0.96f)
												  : vox::Vec4(0.08f, 0.11f, 0.16f, 0.92f));
			renderer.draw_rect_outline(row.x, row.y, row.w, row.h, selected ? 1.5f : 1.0f,
									   selected ? vox::Vec4(0.46f, 0.80f, 1.0f, 0.98f)
												: vox::Vec4(0.18f, 0.24f, 0.34f, 0.80f));
			renderer.draw_rect(row.x + 7.0f, row.y + 7.0f, 34.0f, 34.0f,
							   config_valid ? vox::Vec4(0.16f, 0.24f, 0.34f, 1.0f) : vox::Vec4(0.48f, 0.16f, 0.16f, 1.0f));
			renderer.draw_text(row.x + 15.0f, row.y + 16.0f, config_valid ? "M" : "!",
							   {0.92f, 0.96f, 1.0f, 1.0f}, 0.72f);
			renderer.draw_text(row.x + 48.0f, row.y + 6.0f, display_name(*mob), {0.95f, 0.97f, 1.0f, 1.0f}, 0.68f);
			renderer.draw_text(row.x + 48.0f, row.y + 26.0f,
							   mob->id + " | " + category(*mob) + (config_valid ? "" : " | invalid"),
							   config_valid ? vox::Vec4(0.62f, 0.74f, 0.88f, 1.0f) : vox::Vec4(1.0f, 0.55f, 0.48f, 1.0f), 0.54f);
		}
		if (hovered && input.lmb_clicked) selected_id_ = mob->id;
		iy += 52.0f;
	}
	ui.pop_clip();
	ui.draw_scrollbar(list_view, float(filtered.size()) * 52.0f + 12.0f, list_scroll_);

	renderer.draw_rect(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
	renderer.draw_rect_outline(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});
	StudioMob* current = mobs.find(selected_id_);
	if (!current) {
		renderer.draw_text(detail_panel.x + 20.0f, detail_panel.y + 20.0f, "No mob selected", {0.7f, 0.75f, 0.82f, 1.0f}, 0.82f);
		return;
	}
	if (!current->valid || !current->data.is_object()) {
		renderer.draw_text(detail_panel.x + 20.0f, detail_panel.y + 20.0f, "Invalid JSON document - read-only", {1.0f, 0.60f, 0.50f, 1.0f}, 0.84f);
		renderer.draw_text(detail_panel.x + 20.0f, detail_panel.y + 50.0f, current->load_error, {0.86f, 0.86f, 0.90f, 1.0f}, 0.66f);
		renderer.draw_text(detail_panel.x + 20.0f, detail_panel.y + 78.0f, current->file_path, {0.64f, 0.74f, 0.84f, 1.0f}, 0.58f);
		return;
	}

	MobJson& config = current->data;
	const float header_h = 70.0f;
	renderer.draw_rect(detail_panel.x + 12.0f, detail_panel.y + 10.0f, detail_panel.w - 24.0f, header_h, {0.09f, 0.12f, 0.18f, 0.96f});
	renderer.draw_rect_outline(detail_panel.x + 12.0f, detail_panel.y + 10.0f, detail_panel.w - 24.0f, header_h, 1.0f,
							   {0.26f, 0.38f, 0.56f, 0.92f});
	renderer.draw_text(detail_panel.x + 24.0f, detail_panel.y + 20.0f,
					   display_name(*current) + (current->dirty ? " *" : ""), {0.96f, 0.98f, 1.0f, 1.0f}, 0.92f);
	renderer.draw_text(detail_panel.x + 24.0f, detail_panel.y + 46.0f,
					   "ID: " + current->id + " | Category: " + category(*current) + " | JSON data editor", {0.66f, 0.80f, 0.94f, 1.0f}, 0.64f);
	const auto current_validation = MobDataStore::validate_definition(*current);
	if (!current_validation.ok) {
		renderer.draw_text(detail_panel.x + detail_panel.w - 310.0f, detail_panel.y + 22.0f,
					   "Needs repair: " + current_validation.errors.front(), {1.0f, 0.66f, 0.50f, 1.0f}, 0.56f);
	}

	const editor::Rect editor_area{detail_panel.x + 12.0f, detail_panel.y + 90.0f,
								   detail_panel.w - 24.0f, detail_panel.h - 102.0f};
	const float nav_w = std::clamp(editor_area.w * 0.27f, 168.0f, 220.0f);
	const editor::Rect nav{editor_area.x, editor_area.y, nav_w, editor_area.h};
	const editor::Rect properties{nav.x + nav.w + 10.0f, editor_area.y, editor_area.w - nav.w - 10.0f, editor_area.h};
	static const std::vector<std::string> sections{
		"Identification", "Attributes", "Physics", "Movement", "Combat", "Behavior & AI", "Perception",
		"Spawn", "Drops", "Interaction", "Lifecycle", "Environment", "Model", "Animations", "Audio", "Persistence"
	};
	renderer.draw_rect(nav.x, nav.y, nav.w, nav.h, {0.045f, 0.060f, 0.090f, 0.92f});
	renderer.draw_rect_outline(nav.x, nav.y, nav.w, nav.h, 1.0f, {0.18f, 0.24f, 0.34f, 0.88f});
	float ny = nav.y + 8.0f;
	for (const auto& section : sections) {
		const editor::Rect button{nav.x + 6.0f, ny, nav.w - 12.0f, 30.0f};
		const bool active = active_section_ == section;
		if (ui.button(section, button, active, active ? vox::Vec4(0.18f, 0.46f, 0.74f, 0.96f) : vox::Vec4(0.12f, 0.16f, 0.23f, 0.94f), 0.62f))
			active_section_ = section;
		ny += 34.0f;
	}

	if (properties.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) detail_scroll_ -= input.scroll_y * 42.0f;
	renderer.draw_rect(properties.x, properties.y, properties.w, properties.h, {0.045f, 0.060f, 0.090f, 0.92f});
	renderer.draw_rect_outline(properties.x, properties.y, properties.w, properties.h, 1.0f, {0.18f, 0.24f, 0.34f, 0.88f});
	ui.push_clip(properties);
	const float x = properties.x + 10.0f;
	const float width = properties.w - 30.0f;
	float y = properties.y + 8.0f - detail_scroll_;
	const float y_start = y;
	bool modified = false;
	auto string_field = [&](const std::string& key, const std::string& label, std::string& value, bool spaces = true) {
		if (ui.text_field("mob_" + current->id + "_" + key, label, value, x, y, width, "Mob JSON: " + key, spaces)) modified = true;
	};
	auto float_field = [&](const std::string& path, const std::string& label, MobJson& object, const char* key,
						   float min_value, float max_value, float step, int decimals) {
		float value = object.contains(key) && object[key].is_number() ? object[key].get<float>() : min_value;
		if (ui.slider_float("mob_" + current->id + "_" + path, label, value, min_value, max_value, step, decimals, x, y, width)) {
			object[key] = value;
			modified = true;
		}
	};
	auto vector3_field = [&](const std::string& path, const std::string& label, MobJson& object, const char* key,
							 float min_value, float max_value, float step, int decimals) {
		MobJson value = object.contains(key) ? object[key] : MobJson::array({0.0, 0.0, 0.0});
		if (!value.is_array() || value.size() != 3) value = MobJson::array({0.0, 0.0, 0.0});
		const char* axes[] = {"X", "Y", "Z"};
		bool changed = false;
		for (int axis = 0; axis < 3; ++axis) {
			float component = value[axis].is_number() ? value[axis].get<float>() : 0.0f;
			if (!std::isfinite(component) || component < min_value || component > max_value) component = 0.0f;
			if (ui.slider_float("mob_" + current->id + "_" + path + "_" + axes[axis],
				label + " " + axes[axis], component, min_value, max_value, step, decimals, x, y, width)) {
				value[axis] = component;
				changed = true;
			}
		}
		if (changed) {
			object[key] = value;
			modified = true;
		}
	};
	auto int_field = [&](const std::string& path, const std::string& label, MobJson& object, const char* key, int min_value, int max_value) {
		int value = object.contains(key) && object[key].is_number_integer() ? object[key].get<int>() : min_value;
		if (ui.slider_int("mob_" + current->id + "_" + path, label, value, min_value, max_value, x, y, width)) {
			object[key] = value;
			modified = true;
		}
	};
	auto bool_field = [&](const std::string& label, MobJson& object, const char* key) {
		bool value = object.contains(key) && object[key].is_boolean() ? object[key].get<bool>() : false;
		if (ui.toggle(label, value, x, y, width, "Persisted to this mob's JSON")) {
			object[key] = value;
			modified = true;
		}
	};

	if (active_section_ == "Identification") {
		ui.section_header("IDENTIFICATION", x, y, width);
		std::string edited_id = config.contains("id") && config["id"].is_string()
			? config["id"].get<std::string>() : current->id;
		if (ui.text_field("mob_identity_id", "Unique ID", edited_id, x, y, width,
					  "Unique directory-safe ID (letters, digits, '_' or '-')", false)) {
			config["id"] = edited_id;
			modified = true;
		}
		std::string name = display_name(*current);
		string_field("display_name", "Display name", name);
		if (config.value("display_name", std::string{}) != name) { config["display_name"] = name; modified = true; }
		std::string description = config.value("description", std::string{});
		string_field("description", "Description", description);
		if (config.value("description", std::string{}) != description) { config["description"] = description; modified = true; }
		std::string cat = category(*current);
		string_field("category", "Category (extensible)", cat, false);
		if (config.value("category", std::string{}) != cat) { config["category"] = cat; modified = true; }
		std::string family = config.value("family", std::string{});
		string_field("family", "Family", family, false);
		if (config.value("family", std::string{}) != family) { config["family"] = family; modified = true; }
		bool enabled = config.value("enabled", true);
		if (ui.toggle("Enabled", enabled, x, y, width)) { config["enabled"] = enabled; modified = true; }
	} else if (active_section_ == "Attributes") {
		MobJson& attrs = nested(config, "attributes");
		MobJson& health = nested(attrs, "health");
		MobJson& resist = nested(attrs, "resistances");
		ui.section_header("ATTRIBUTES & RESISTANCES", x, y, width);
		float_field("health_max", "Maximum health", health, "max", 1.0f, 1000.0f, 1.0f, 0);
		float_field("health_initial", "Initial health", health, "initial", 1.0f, 1000.0f, 1.0f, 0);
		float_field("health_regen", "Health regeneration", health, "regeneration", 0.0f, 100.0f, 0.1f, 1);
		float_field("health_regen_interval", "Regeneration interval (s)", health, "regeneration_interval", 0.1f, 60.0f, 0.1f, 1);
		float_field("resistance_damage", "General damage resistance", resist, "damage", 0.0f, 1.0f, 0.05f, 2);
		float_field("resistance_fire", "Fire resistance", resist, "fire", 0.0f, 1.0f, 0.05f, 2);
		float_field("resistance_explosion", "Explosion resistance", resist, "explosion", 0.0f, 1.0f, 0.05f, 2);
		float_field("resistance_fall", "Fall resistance", resist, "fall", 0.0f, 1.0f, 0.05f, 2);
		float_field("resistance_knockback", "Knockback resistance", resist, "knockback", 0.0f, 1.0f, 0.05f, 2);
		int_field("experience", "Experience on death", attrs, "experience", 0, 10000);
		float_field("size", "Size multiplier", attrs, "size_multiplier", 0.1f, 10.0f, 0.1f, 1);
		float_field("aggression", "Aggression", attrs, "aggression", 0.0f, 1.0f, 0.05f, 2);
	} else if (active_section_ == "Physics") {
		MobJson& physics = nested(config, "physics");
		MobJson& hitbox = nested(physics, "hitbox");
		ui.section_header("PHYSICS & COLLISION", x, y, width);
		renderer.draw_text(x, y, "Runtime applies gravity, block/entity collision, pushability, push resistance and configured step height.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.54f);
		y += 22.0f;
		float_field("hitbox_width", "Hitbox width", hitbox, "width", 0.05f, 16.0f, 0.05f, 2);
		float_field("hitbox_height", "Hitbox height", hitbox, "height", 0.05f, 16.0f, 0.05f, 2);
		float_field("hitbox_depth", "Hitbox depth", hitbox, "depth", 0.05f, 16.0f, 0.05f, 2);
		vector3_field("hitbox_offset", "Hitbox offset", hitbox, "offset", -64.0f, 64.0f, 0.05f, 2);
		float_field("gravity", "Gravity multiplier", physics, "gravity", 0.0f, 5.0f, 0.05f, 2);
		float_field("push_resistance", "Push resistance", physics, "push_resistance", 0.0f, 1.0f, 0.05f, 2);
		renderer.draw_text(x, y + 3.0f, "Gravity is applied in the runtime; zero disables gravity outside water. Push resistance combines with attribute knockback resistance.", {0.80f, 0.84f, 0.90f, 1.0f}, 0.54f);
		y += 22.0f;
		float_field("step_height", "Maximum step height", physics, "step_height", 0.0f, 4.0f, 0.05f, 2);
		bool_field("Can be pushed", physics, "pushable");
		bool_field("Collides with blocks", physics, "block_collision");
		bool_field("Collides with entities", physics, "entity_collision");
		bool_field("Water collision", physics, "water_collision");
		bool_field("Lava collision", physics, "lava_collision");
	} else if (active_section_ == "Movement") {
		MobJson& movement = nested(config, "movement");
		ui.section_header("MOVEMENT", x, y, width);
		renderer.draw_text(x, y, "Runtime applies speed, rotation, acceleration/deceleration, grounded jumping, and walk/run capability. Flight and climbing are not wired.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.54f);
		y += 22.0f;
		float_field("walk_speed", "Walk speed", movement, "walk_speed", 0.0f, 20.0f, 0.1f, 1);
		float_field("run_speed", "Run speed", movement, "run_speed", 0.0f, 30.0f, 0.1f, 1);
		float_field("chase_speed", "Chase speed", movement, "chase_speed", 0.0f, 30.0f, 0.1f, 1);
		float_field("rotation_speed", "Rotation speed (degrees/s)", movement, "rotation_speed", 0.0f, 720.0f, 5.0f, 0);
		float_field("acceleration", "Acceleration (units/s²)", movement, "acceleration", 0.0f, 20.0f, 0.1f, 1);
		float_field("deceleration", "Deceleration (units/s²)", movement, "deceleration", 0.0f, 20.0f, 0.1f, 1);
		float_field("jump_force", "Jump force", movement, "jump_force", 0.0f, 20.0f, 0.1f, 1);
		bool_field("Can walk", movement, "can_walk"); bool_field("Can run", movement, "can_run");
		bool_field("Can jump", movement, "can_jump");
		bool_field("Can swim", movement, "can_swim"); bool_field("Can fly", movement, "can_fly");
		bool_field("Can climb", movement, "can_climb"); bool_field("Can float", movement, "can_float");
	} else if (active_section_ == "Combat") {
		MobJson& combat = nested(config, "combat");
		ui.section_header("COMBAT", x, y, width);
		renderer.draw_text(x, y, "Runtime combat tuning applies to the built-in spider and skeleton behaviors.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.56f);
		y += 22.0f;
		bool_field("Can attack", combat, "can_attack"); bool_field("Can receive damage", combat, "can_receive_damage");
		float_field("combat_damage", "Base damage", combat, "base_damage", 0.0f, 1000.0f, 0.5f, 1);
		float_field("combat_range", "Attack range", combat, "attack_range", 0.0f, 64.0f, 0.1f, 1);
		float_field("combat_interval", "Attack interval (s)", combat, "attack_interval", 0.05f, 60.0f, 0.05f, 2);
		float_field("attack_chance", "Attack chance", combat, "attack_chance", 0.0f, 1.0f, 0.05f, 2);
		float_field("combat_windup", "Windup (s)", combat, "windup", 0.0f, 30.0f, 0.05f, 2);
		float_field("combat_recovery", "Recovery (s)", combat, "recovery", 0.0f, 30.0f, 0.05f, 2);
		static const std::vector<std::string> attack_types{"melee", "projectile", "ranged", "area", "special"};
		std::string type = combat.value("attack_type", std::string("melee"));
		int selected = 0;
		for (size_t i = 0; i < attack_types.size(); ++i) if (attack_types[i] == type) selected = int(i);
		if (ui.enum_row("Attack type", selected, attack_types, x, y, width)) { combat["attack_type"] = attack_types[size_t(selected)]; modified = true; }
		float_field("target_range", "Target detection range", combat, "target_detection_range", 0.0f, 128.0f, 0.5f, 1);
	} else if (active_section_ == "Behavior & AI") {
		MobJson& ai = nested(config, "ai");
		MobJson& behaviors = ai["behaviors"];
		if (!behaviors.is_array()) behaviors = MobJson::array();
		ui.section_header("PRIORITIZED BEHAVIORS", x, y, width);
		renderer.draw_text(x, y, "Runtime supports prioritized behaviors, target/health/time conditions and distance/duration gates; the highest eligible priority wins.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.56f);
		y += 24.0f;
		for (size_t i = 0; i < behaviors.size(); ++i) {
			if (!behaviors[i].is_object()) continue;
			MobJson& behavior = behaviors[i];
			renderer.draw_text(x, y + 5.0f, "#" + std::to_string(i + 1), {0.72f, 0.84f, 0.96f, 1.0f}, 0.62f);
			y += 20.0f;
			bool enabled = behavior.value("enabled", true);
			if (ui.toggle("Enabled", enabled, x, y, width)) { behavior["enabled"] = enabled; modified = true; }
			std::string type = behavior.value("type", std::string("idle"));
			static const std::vector<std::string> behavior_types{"idle", "wander", "look_around", "follow_player", "follow_entity", "panic", "chase_target", "attack_target", "flee", "guard", "return_home", "patrol", "stay", "seek_food", "avoid_water", "avoid_sunlight"};
			int selected = 0;
			auto found = std::find(behavior_types.begin(), behavior_types.end(), type);
			if (found != behavior_types.end()) selected = int(found - behavior_types.begin());
			if (ui.enum_row("Behavior", selected, behavior_types, x, y, width)) { behavior["type"] = behavior_types[size_t(selected)]; modified = true; }
			int priority = behavior.value("priority", 0);
			if (ui.slider_int("mob_behavior_priority_" + std::to_string(i), "Priority", priority, 0, 100, x, y, width)) { behavior["priority"] = priority; modified = true; }
			float speed = behavior.value("speed", 1.0f);
			if (ui.slider_float("mob_behavior_speed_" + std::to_string(i), "Speed multiplier", speed, 0.0f, 10.0f, 0.1f, 1, x, y, width)) { behavior["speed"] = speed; modified = true; }
			float activation_distance = behavior.value("activation_distance", 0.0f);
			if (ui.slider_float("mob_behavior_activation_" + std::to_string(i), "Activation distance (0 = unrestricted)", activation_distance, 0.0f, 4096.0f, 1.0f, 0, x, y, width)) { behavior["activation_distance"] = activation_distance; modified = true; }
			float interrupt_distance = behavior.value("interrupt_distance", 0.0f);
			if (ui.slider_float("mob_behavior_interrupt_" + std::to_string(i), "Interrupt distance (0 = unrestricted)", interrupt_distance, 0.0f, 4096.0f, 1.0f, 0, x, y, width)) { behavior["interrupt_distance"] = interrupt_distance; modified = true; }
			float max_duration = behavior.value("max_duration", 0.0f);
			if (ui.slider_float("mob_behavior_duration_" + std::to_string(i), "Maximum duration (s, 0 = unlimited)", max_duration, 0.0f, 3600.0f, 1.0f, 0, x, y, width)) { behavior["max_duration"] = max_duration; modified = true; }
			if (!behavior.contains("conditions") || !behavior["conditions"].is_object())
				behavior["conditions"] = MobJson{{"operator", "AND"}, {"rules", MobJson::array()}};
			static const std::vector<std::string> logic_types{"AND", "OR", "NOT"};
			static const std::vector<std::string> condition_types{"has_target", "target_visible", "is_hurt", "is_night", "health_below", "health_above", "target_distance_below", "target_distance_above"};
			std::function<void(MobJson&, const std::string&, int)> draw_condition_group;
			draw_condition_group = [&](MobJson& group, const std::string& path, int depth) {
				if (!group.is_object()) return;
				if (!group.contains("operator") || !group["operator"].is_string()) {
					group["operator"] = "AND";
					modified = true;
				}
				if (!group.contains("rules") || !group["rules"].is_array()) {
					group["rules"] = MobJson::array();
					modified = true;
				}
				std::string logic = group.value("operator", std::string("AND"));
				int logic_index = 0;
				for (size_t option = 0; option < logic_types.size(); ++option) if (logic_types[option] == logic) logic_index = int(option);
				if (ui.enum_row("Condition logic " + path, logic_index, logic_types, x, y, width)) {
					group["operator"] = logic_types[size_t(logic_index)];
					modified = true;
				}
				bool remove_rule = false;
				size_t remove_rule_index = 0;
				for (size_t rule_index = 0; rule_index < group["rules"].size(); ++rule_index) {
					MobJson& rule = group["rules"][rule_index];
					const std::string rule_path = path + "_" + std::to_string(rule_index);
					if (rule.is_object() && rule.contains("operator")) {
						renderer.draw_text(x, y + 3.0f, "Nested condition group", {0.72f, 0.84f, 0.96f, 1.0f}, 0.54f);
						y += 20.0f;
						draw_condition_group(rule, rule_path, depth + 1);
					} else if (!rule.is_object() || !rule.contains("type") || !rule["type"].is_string() ||
						std::find(condition_types.begin(), condition_types.end(), rule.value("type", std::string{})) == condition_types.end()) {
						renderer.draw_text(x, y + 3.0f, "Unsupported condition preserved in the saved JSON.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.52f);
						y += 20.0f;
					} else {
						const std::string condition_type = rule["type"].get<std::string>();
						int condition_index = int(std::find(condition_types.begin(), condition_types.end(), condition_type) - condition_types.begin());
						if (ui.enum_row("Condition " + rule_path, condition_index, condition_types, x, y, width)) {
							rule["type"] = condition_types[size_t(condition_index)];
							if (condition_types[size_t(condition_index)] == "health_below" || condition_types[size_t(condition_index)] == "health_above") rule["value"] = 0.5;
							else if (condition_types[size_t(condition_index)] == "target_distance_below" || condition_types[size_t(condition_index)] == "target_distance_above") rule["value"] = 8.0;
							modified = true;
						}
						const std::string edited_type = rule.value("type", std::string{});
						if (edited_type == "health_below" || edited_type == "health_above") {
							float threshold = rule.value("value", 0.5f);
						if (ui.slider_float("mob_condition_value_" + rule_path, "Health fraction", threshold, 0.0f, 1.0f, 0.05f, 2, x, y, width)) { rule["value"] = threshold; modified = true; }
						} else if (edited_type == "target_distance_below" || edited_type == "target_distance_above") {
							float threshold = rule.value("value", 8.0f);
						if (ui.slider_float("mob_condition_value_" + rule_path, "Target distance", threshold, 0.0f, 4096.0f, 1.0f, 0, x, y, width)) { rule["value"] = threshold; modified = true; }
						}
					}
					if (ui.button("Remove condition " + rule_path, {x, y, width, 24.0f}, false, {0.52f, 0.20f, 0.20f, 0.95f}, 0.56f)) {
						remove_rule = true;
						remove_rule_index = rule_index;
						break;
					}
					y += 28.0f;
				}
				if (remove_rule) {
					group["rules"].erase(group["rules"].begin() + static_cast<MobJson::difference_type>(remove_rule_index));
					modified = true;
				}
				if (group["rules"].size() < 64) {
					if (ui.button("+ Add condition " + path, {x, y, width, 24.0f}, false, {0.18f, 0.40f, 0.62f, 0.95f}, 0.56f)) {
						group["rules"].push_back(MobJson{{"type", "target_visible"}});
						modified = true;
					}
					y += 26.0f;
					if (depth < 8) {
						if (ui.button("+ Add nested group " + path, {x, y, width, 24.0f}, false, {0.24f, 0.42f, 0.60f, 0.95f}, 0.56f)) {
							group["rules"].push_back(MobJson{{"operator", "AND"}, {"rules", MobJson::array()}});
							modified = true;
						}
						y += 26.0f;
					}
				}
			};
			draw_condition_group(behavior["conditions"], std::to_string(i), 0);
			if (ui.button("Remove behavior", {x, y, width, 26.0f}, false, {0.62f, 0.22f, 0.22f, 0.96f}, 0.62f)) {
				behaviors.erase(behaviors.begin() + static_cast<MobJson::difference_type>(i)); modified = true; break;
			}
			y += 31.0f;
		}
		renderer.draw_text(x, y + 4.0f, "Data-only behaviors: entity follow, guard, return home, patrol, seek food and avoid sunlight.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.54f);
		y += 22.0f;
		if (ui.button("+ Add behavior", {x, y, width, 28.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.64f)) {
			behaviors.push_back(MobJson{{"type", "wander"}, {"enabled", true}, {"priority", 1}, {"speed", 1.0},
										{"activation_distance", 0.0}, {"interrupt_distance", 0.0}, {"max_duration", 0.0},
										{"conditions", MobJson{{"operator", "AND"}, {"rules", MobJson::array()}}}});
			modified = true;
		}
	} else if (active_section_ == "Perception") {
		MobJson& perception = nested(nested(config, "ai"), "perception");
		ui.section_header("PERCEPTION", x, y, width);
		float_field("vision_radius", "Vision radius", perception, "vision_radius", 0.0f, 256.0f, 0.5f, 1);
		float_field("field_of_view", "Field of view (degrees)", perception, "field_of_view_degrees", 0.0f, 360.0f, 1.0f, 0);
		float_field("hearing_radius", "Hearing radius", perception, "hearing_radius", 0.0f, 256.0f, 0.5f, 1);
		float_field("aggression_distance", "Aggression distance", perception, "aggression_distance", 0.0f, 256.0f, 0.5f, 1);
		float_field("target_memory", "Target memory (s)", perception, "target_memory_seconds", 0.0f, 3600.0f, 1.0f, 0);
		bool_field("Require line of sight", perception, "requires_line_of_sight");
		bool_field("Detect players", perception, "detect_players"); bool_field("Detect other entities", perception, "detect_entities");
		bool_field("Detect sounds", perception, "detect_sounds"); bool_field("Detect received damage", perception, "detect_damage");
		bool_field("See in darkness", perception, "see_in_dark");
	} else if (active_section_ == "Spawn") {
		MobJson& spawn = nested(config, "spawn");
		MobJson& natural = nested(spawn, "natural");
		MobJson& altitude = nested(spawn, "altitude");
		MobJson& surface = nested(spawn, "surface");
		MobJson& light = nested(spawn, "light");
		ui.section_header("NATURAL SPAWN", x, y, width);
		bool_field("Enable natural spawn", natural, "enabled");
		float_field("spawn_chance", "Spawn chance", natural, "chance", 0.0f, 1.0f, 0.01f, 2);
		ui.section_header("TIME OF DAY (DAY/NIGHT ONLY)", x, y, width);
		if (!spawn.contains("time_of_day") || !spawn["time_of_day"].is_array()) spawn["time_of_day"] = MobJson::array({"any"});
		for (const std::string phase : {"day", "night", "any"}) {
			const bool selected = std::find(spawn["time_of_day"].begin(), spawn["time_of_day"].end(), phase) != spawn["time_of_day"].end();
			if (ui.button(std::string(selected ? "[x] " : "[ ] ") + phase, {x, y, width, 25.0f}, selected,
				selected ? vox::Vec4(0.18f, 0.46f, 0.68f, 0.96f) : vox::Vec4(0.12f, 0.16f, 0.23f, 0.94f), 0.60f)) {
				if (phase == "any") {
					spawn["time_of_day"] = selected ? MobJson::array() : MobJson::array({"any"});
				} else {
					for (auto it = spawn["time_of_day"].begin(); it != spawn["time_of_day"].end();) {
						if (*it == "any") it = spawn["time_of_day"].erase(it);
						else ++it;
					}
					auto it = std::find(spawn["time_of_day"].begin(), spawn["time_of_day"].end(), phase);
					if (selected) {
						if (it != spawn["time_of_day"].end()) spawn["time_of_day"].erase(it);
					} else spawn["time_of_day"].push_back(phase);
				}
				modified = true;
			}
			y += 28.0f;
		}
		int_field("spawn_group_min", "Minimum group size", natural, "group_min", 1, 128);
		int_field("spawn_group_max", "Maximum group size", natural, "group_max", 1, 128);
		int_field("population_limit", "Population limit", natural, "population_limit", 0, 10000);
		float_field("spawn_min_player_distance", "Minimum player distance", natural, "min_player_distance", 0.0f, 1024.0f, 1.0f, 0);
		float_field("spawn_max_player_distance", "Maximum player distance", natural, "max_player_distance", 0.0f, 2048.0f, 1.0f, 0);
		int_field("spawn_altitude_min", "Minimum altitude", altitude, "min", 1, 240);
		int_field("spawn_altitude_max", "Maximum altitude", altitude, "max", 1, 240);
		bool_field("Allow caves", altitude, "allow_caves"); bool_field("Spawn on surface", altitude, "surface");
		bool_field("Require solid ground", surface, "solid_required");
		bool_field("Require free space above", surface, "free_space_above");
		bool_field("Allow spawning in water", surface, "allow_water");
		bool_field("Allow spawning in lava", surface, "allow_lava");

		ui.section_header("BIOME FILTER", x, y, width);
		if (!spawn.contains("biomes") || !spawn["biomes"].is_array()) spawn["biomes"] = MobJson::array();
		for (size_t i = 0; i < spawn["biomes"].size(); ++i) {
			if (spawn["biomes"][i].is_string()) {
				std::string biome_name = spawn["biomes"][i].get<std::string>();
				if (ui.text_field("mob_spawn_biome_" + std::to_string(i), "Biome registry name", biome_name, x, y, width, "Exact name from the world's biome registry")) {
					spawn["biomes"][i] = biome_name;
					modified = true;
				}
			} else if (spawn["biomes"][i].is_number_integer()) {
				renderer.draw_text(x, y + 4.0f, "Biome ID: " + spawn["biomes"][i].dump(), {0.80f, 0.84f, 0.90f, 1.0f}, 0.58f);
				y += 22.0f;
			}
			if (ui.button("Remove biome", {x, y, width, 25.0f}, false, {0.62f, 0.22f, 0.22f, 0.96f}, 0.60f)) {
				spawn["biomes"].erase(spawn["biomes"].begin() + static_cast<MobJson::difference_type>(i));
				modified = true;
				break;
			}
			y += 29.0f;
		}
		if (ui.button("+ Add biome name", {x, y, width, 26.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.60f)) {
			spawn["biomes"].push_back("");
			modified = true;
		}
		y += 30.0f;
		if (biome_registry_load_failed_) {
			renderer.draw_text(x, y + 4.0f, "Could not load biome_registry.json; biome filters can still be entered by name.", {1.0f, 0.68f, 0.50f, 1.0f}, 0.54f);
			y += 22.0f;
		} else {
			ui.section_header("REGISTERED BIOMES", x, y, width);
			for (const auto& [biome_id, biome_name] : biome_options_) {
				const bool selected = std::any_of(spawn["biomes"].begin(), spawn["biomes"].end(), [&](const MobJson& value) {
					return (value.is_number_integer() && value.get<double>() == double(biome_id)) ||
						(value.is_string() && value.get<std::string>() == biome_name);
				});
				const std::string label = std::string(selected ? "[x] " : "[ ] ") + biome_name + " (#" + std::to_string(biome_id) + ")";
				if (ui.button(label, {x, y, width, 26.0f}, selected,
					selected ? vox::Vec4(0.18f, 0.46f, 0.68f, 0.96f) : vox::Vec4(0.12f, 0.16f, 0.23f, 0.94f), 0.58f)) {
					for (auto it = spawn["biomes"].begin(); it != spawn["biomes"].end();) {
						const bool matches = (it->is_number_integer() && it->get<double>() == double(biome_id)) ||
							(it->is_string() && it->get<std::string>() == biome_name);
						if (matches) it = spawn["biomes"].erase(it);
						else ++it;
					}
					if (!selected) spawn["biomes"].push_back(biome_id);
					modified = true;
				}
				y += 29.0f;
			}
		}

		auto block_filter = [&](const char* key, const std::string& title) {
			if (!surface.contains(key) || !surface[key].is_array()) surface[key] = MobJson::array();
			MobJson& ids = surface[key];
			ui.section_header(title, x, y, width);
			for (size_t i = 0; i < ids.size(); ++i) {
				if (!ids[i].is_number_integer()) continue;
				const double raw_block_id = ids[i].get<double>();
				if (!std::isfinite(raw_block_id) || std::floor(raw_block_id) != raw_block_id || raw_block_id < 0.0 || raw_block_id > 1023.0) continue;
				const int block_id = static_cast<int>(raw_block_id);
				const StudioBlock* block = data.find_block(static_cast<uint16_t>(block_id));
				const std::string label = (block ? block->display_name : "Unknown block") + " (#" + std::to_string(block_id) + ") - remove";
				if (ui.button(label, {x, y, width, 26.0f}, false, {0.28f, 0.34f, 0.45f, 0.94f}, 0.58f)) {
					ids.erase(ids.begin() + static_cast<MobJson::difference_type>(i));
					modified = true;
					break;
				}
				y += 29.0f;
			}
			if (ui.button("+ Add registered block", {x, y, width, 26.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.60f)) {
				const std::string data_key = key;
				pickers.open_block_picker(title, data.next_free_block_id(), false,
					[current, &mobs, data_key](bool has_value, uint16_t chosen_id) {
						if (!has_value || !current->data.contains("surface") || !current->data["surface"].contains(data_key) ||
							!current->data["surface"][data_key].is_array()) return;
						MobJson& selected_ids = current->data["surface"][data_key];
						if (std::find(selected_ids.begin(), selected_ids.end(), chosen_id) == selected_ids.end()) selected_ids.push_back(chosen_id);
						mobs.mark_dirty(*current);
					});
			}
			y += 30.0f;
		};
		block_filter("allowed_blocks", "ALLOWED GROUND BLOCKS (empty = any)");
		block_filter("forbidden_blocks", "FORBIDDEN GROUND BLOCKS");

		renderer.draw_text(x, y + 4.0f, "Light/time filters are saved but not enforced: runtime has no world-light API or time phase data.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.54f);
		y += 22.0f;
		int_field("spawn_light_min", "Minimum light (stored only)", light, "min", 0, 15);
		int_field("spawn_light_max", "Maximum light (stored only)", light, "max", 0, 15);
		y += 26.0f;
	} else if (active_section_ == "Drops") {
		MobJson& drops = nested(config, "drops");
		if (!drops.contains("tables") || !drops["tables"].is_array()) drops["tables"] = MobJson::array();
		ui.section_header("DROP TABLES", x, y, width);
		renderer.draw_text(x, y, "Registered items roll independently on death; runtime supports up to 64 entries.", {0.76f, 0.82f, 0.90f, 1.0f}, 0.56f);
		y += 24.0f;
		for (size_t ti = 0; ti < drops["tables"].size(); ++ti) {
			MobJson& table = drops["tables"][ti];
			if (!table.is_object()) continue;
			std::string table_name = table.value("name", std::string("default"));
			string_field("drop_table_" + std::to_string(ti), "Table name", table_name);
			if (table.value("name", std::string{}) != table_name) { table["name"] = table_name; modified = true; }
			if (!table.contains("entries") || !table["entries"].is_array()) table["entries"] = MobJson::array();
			for (size_t ei = 0; ei < table["entries"].size(); ++ei) {
				MobJson& entry = table["entries"][ei];
				if (!entry.is_object()) continue;
				int item_id = entry.value("item_id", 0);
				const uint16_t selected_item_id = static_cast<uint16_t>(std::clamp(item_id, 0, 65535));
				const StudioItem* selected_item = data.find_item(selected_item_id);
				const std::string item_label = selected_item
					? ("Item #" + std::to_string(selected_item_id) + "  " + selected_item->display_name)
					: ("Select registered item (current #" + std::to_string(item_id) + ")");
				if (ui.button(item_label, {x, y, width, 28.0f}, false, {0.20f, 0.44f, 0.72f, 0.95f}, 0.62f,
						  "Choose an item from the actual registered item list")) {
					pickers.open_item_picker("Select Mob Drop Item", selected_item_id, false,
						[current, &mobs, ti, ei](bool has_value, uint16_t chosen_id) {
							if (!has_value || !current->data.contains("drops") || !current->data["drops"].contains("tables") ||
								!current->data["drops"]["tables"].is_array() || ti >= current->data["drops"]["tables"].size()) return;
							MobJson& entries = current->data["drops"]["tables"][ti]["entries"];
							if (!entries.is_array() || ei >= entries.size()) return;
							entries[ei]["item_id"] = chosen_id;
							mobs.mark_dirty(*current);
						});
				}
				y += 32.0f;
				int minimum = entry.value("min_count", 1);
				if (ui.slider_int("mob_drop_min_" + std::to_string(ti) + "_" + std::to_string(ei), "Minimum count", minimum, 1, 64, x, y, width)) { entry["min_count"] = minimum; modified = true; }
				int maximum = entry.value("max_count", minimum);
				if (ui.slider_int("mob_drop_max_" + std::to_string(ti) + "_" + std::to_string(ei), "Maximum count", maximum, minimum, 64, x, y, width)) { entry["max_count"] = maximum; modified = true; }
				float chance = entry.value("chance", 1.0f);
				if (ui.slider_float("mob_drop_chance_" + std::to_string(ti) + "_" + std::to_string(ei), "Drop chance", chance, 0.0f, 1.0f, 0.01f, 2, x, y, width)) { entry["chance"] = chance; modified = true; }
				if (ui.button("Remove drop", {x, y, width, 26.0f}, false, {0.62f, 0.22f, 0.22f, 0.96f}, 0.62f)) { table["entries"].erase(table["entries"].begin() + static_cast<MobJson::difference_type>(ei)); modified = true; break; }
				y += 30.0f;
			}
			if (ui.button("+ Add item drop", {x, y, width, 27.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.62f)) {
				table["entries"].push_back(MobJson{{"item_id", data.next_free_item_id()}, {"min_count", 1}, {"max_count", 1}, {"chance", 1.0}}); modified = true;
			}
			y += 31.0f;
		}
		if (ui.button("+ Add drop table", {x, y, width, 27.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.62f)) {
			drops["tables"].push_back(MobJson{{"name", "table_" + std::to_string(drops["tables"].size() + 1)}, {"entries", MobJson::array()}}); modified = true;
		}
	} else if (active_section_ == "Interaction") {
		MobJson& interaction = nested(config, "interaction");
		ui.section_header("PLAYER INTERACTION", x, y, width);
		bool_field("Can be tamed", interaction, "tameable"); bool_field("Can be fed", interaction, "feedable");
		bool_field("Can reproduce", interaction, "breedable"); bool_field("Can be mounted", interaction, "mountable");
		bool_field("Can be led", interaction, "leashable"); bool_field("Can be named", interaction, "custom_name");
		bool_field("Can trade", interaction, "tradeable");
		float_field("interaction_distance", "Interaction distance", interaction, "interaction_distance", 0.0f, 32.0f, 0.1f, 1);
		auto interaction_item_list = [&](const char* key, const std::string& title) {
			if (!interaction.contains(key) || !interaction[key].is_array()) interaction[key] = MobJson::array();
			MobJson& ids = interaction[key];
			ui.section_header(title, x, y, width);
			for (size_t i = 0; i < ids.size(); ++i) {
				if (!ids[i].is_number_integer()) continue;
				const double raw_id = ids[i].get<double>();
				if (!std::isfinite(raw_id) || std::floor(raw_id) != raw_id || raw_id < 0.0 || raw_id > 65535.0) continue;
				const uint16_t item_id = static_cast<uint16_t>(raw_id);
				const StudioItem* item = data.find_item(item_id);
				const std::string label = (item ? item->display_name : "Unknown item") + " (#" + std::to_string(item_id) + ") - remove";
				if (ui.button(label, {x, y, width, 26.0f}, false, {0.28f, 0.34f, 0.45f, 0.94f}, 0.58f)) {
					ids.erase(ids.begin() + static_cast<MobJson::difference_type>(i));
					modified = true;
					break;
				}
				y += 29.0f;
			}
			if (ui.button("+ Add registered item", {x, y, width, 26.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.60f)) {
				const std::string data_key = key;
				pickers.open_item_picker(title, data.next_free_item_id(), false,
					[current, &mobs, data_key](bool has_value, uint16_t chosen_id) {
						if (!has_value || !current->data.contains("interaction") || !current->data["interaction"].contains(data_key) ||
							!current->data["interaction"][data_key].is_array()) return;
						MobJson& selected_ids = current->data["interaction"][data_key];
						if (std::find(selected_ids.begin(), selected_ids.end(), chosen_id) == selected_ids.end()) selected_ids.push_back(chosen_id);
						mobs.mark_dirty(*current);
					});
			}
			y += 30.0f;
		};
		interaction_item_list("breeding_items", "BREEDING ITEMS (runtime accepted items)");
		interaction_item_list("favorite_foods", "FAVORITE FOODS (also accepted for breeding)");
		renderer.draw_text(x, y + 4.0f, "Taming, mounts, leads and trading are stored only; the engine has no corresponding runtime systems.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.54f);
		y += 22.0f;
	} else if (active_section_ == "Lifecycle") {
		MobJson& reproduction = nested(config, "reproduction");
		ui.section_header("REPRODUCTION & LIFECYCLE", x, y, width);
		bool_field("Can reproduce", reproduction, "enabled");
		float_field("growth_time", "Growth time (s)", reproduction, "growth_seconds", 0.0f, 86400.0f, 10.0f, 0);
		float_field("child_scale", "Child scale", reproduction, "child_scale", 0.1f, 1.0f, 0.05f, 2);
		float_field("breed_cooldown", "Breeding interval (s)", reproduction, "breeding_cooldown_seconds", 0.0f, 86400.0f, 30.0f, 0);
		int_field("offspring_min", "Minimum offspring", reproduction, "offspring_min", 1, 32);
		int_field("offspring_max", "Maximum offspring", reproduction, "offspring_max", 1, 32);
		renderer.draw_text(x, y + 4.0f, "Cooldown and litter size run in-game; growth time, child scale and gestation remain data-only.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.54f);
		y += 22.0f;
	} else if (active_section_ == "Environment") {
		MobJson& environment = nested(config, "environment");
		ui.section_header("ENVIRONMENT & SURVIVAL", x, y, width);
		static const std::vector<std::string> breath_types{"air", "water", "none"};
		std::string breath = environment.value("breathing", std::string("air"));
		int selected = breath == "water" ? 1 : breath == "none" ? 2 : 0;
		if (ui.enum_row("Breathing", selected, breath_types, x, y, width)) { environment["breathing"] = breath_types[size_t(selected)]; modified = true; }
		float_field("submerged_time", "Maximum submerged time (s)", environment, "max_submerged_seconds", 0.0f, 3600.0f, 1.0f, 0);
		float_field("air_time", "Maximum time out of water (s)", environment, "max_air_seconds", 0.0f, 3600.0f, 1.0f, 0);
		float_field("drowning_damage", "Drowning / suffocation damage per second", environment, "drowning_damage", 0.0f, 100.0f, 0.5f, 1);
		float_field("fall_damage", "Fall damage multiplier (0 = immune)", environment, "fall_damage_multiplier", 0.0f, 10.0f, 0.1f, 1);
		bool_field("Fire resistant", environment, "fire_resistant"); bool_field("Lava resistant", environment, "lava_resistant");
		bool_field("Survives in water", environment, "survives_water"); bool_field("Survives in lava", environment, "survives_lava");
		renderer.draw_text(x, y + 4.0f, "Runtime: air breathers drown underwater and water breathers suffocate out of water after their respective grace periods.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.54f);
		y += 22.0f;
		renderer.draw_text(x, y + 4.0f, "Fall multiplier is applied on safe-ground landings; water landings do not cause fall damage. Lava immunity works; fire, temperature and food needs remain unsupported.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.52f);
		y += 22.0f;
	} else if (active_section_ == "Model") {
		ui.section_header("CUBE MODEL", x, y, width);
		MobJson& model = nested(config, "model");
		std::string builtin = model.value("builtin_type", std::string{});
		string_field("builtin_type", "Runtime entity type", builtin, false);
		if (model.value("builtin_type", std::string{}) != builtin) { model["builtin_type"] = builtin; modified = true; }
		if (ui.button("Create / use cube model", {x, y, width, 28.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.62f)) {
			model["format"] = "cubes_v1";
			model["texture_size"] = MobJson::array({64, (builtin == "sheep" || builtin == "steve") ? 64 : 32});
			model["parts"] = MobJson::array({MobJson{{"name", "body"}, {"parent", -1},
				{"pivot", MobJson::array({0, 0, 0})}, {"rotation", MobJson::array({0, 0, 0})},
				{"cubes", MobJson::array({MobJson{{"origin", MobJson::array({-4, 0, -4})},
					{"size", MobJson::array({8, 8, 8})}, {"uv", MobJson::array({0, 0})}}})}}});
			modified = true;
		}
		y += 34.0f;
		if (ui.button("Use built-in geometry", {x, y, width, 26.0f}, false, {0.22f, 0.29f, 0.38f, 0.96f}, 0.58f)) {
			model["format"] = "builtin";
			modified = true;
		}
		y += 31.0f;
		if (model.value("format", std::string("builtin")) != "cubes_v1") {
			renderer.draw_text(x, y, "Built-in mesh is active. Supported runtime types: pig, cow, sheep, spider, skeleton.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.54f);
			y += 23.0f;
		} else {
			renderer.draw_text(x, y, "Cube meshes render in-game through Vulkan. UV uses the standard unfolded box layout.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.52f);
			y += 22.0f;
			std::string texture_path = model.value("texture", std::string{});
			renderer.draw_text(x, y, "Texture: " + (texture_path.empty() ? std::string("built-in atlas") : texture_path), {0.72f, 0.84f, 0.90f, 1.0f}, 0.50f);
			y += 21.0f;
			if (ui.button("Import mob texture PNG", {x, y, width, 25.0f}, false, {0.18f, 0.42f, 0.32f, 0.96f}, 0.56f)) {
				std::string imported_path, import_error;
				if (pickers.import_mob_texture(data.assets_dir(), current->id, imported_path, import_error)) {
					model["texture"] = imported_path;
					modified = true;
					if (toast) toast("Mob texture imported", {0.18f, 0.56f, 0.38f, 0.96f});
				} else if (!import_error.empty() && toast) {
					toast(import_error, {0.72f, 0.25f, 0.20f, 0.96f});
				}
			}
			y += 29.0f;
			renderer.draw_text(x, y, "Per-face UV supports independent atlas regions, rotation, and mirroring.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.52f);
			y += 22.0f;
			const int expected_texture_height = (builtin == "sheep" || builtin == "steve") ? 64 : 32;
			if (!model.contains("texture_size") || !model["texture_size"].is_array() || model["texture_size"].size() != 2 ||
				model["texture_size"][0] != 64 || model["texture_size"][1] != expected_texture_height) {
				model["texture_size"] = MobJson::array({64, expected_texture_height});
				modified = true;
			}
			if (!model.contains("parts") || !model["parts"].is_array()) { model["parts"] = MobJson::array(); modified = true; }
			renderer.draw_text(x, y, "Built-in texture atlas: 64 x " + std::to_string(expected_texture_height) + " pixels.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.52f);
			y += 22.0f;
			if (model["parts"].size() < 128 && ui.button("+ Add part", {x, y, width, 26.0f}, false, {0.18f, 0.42f, 0.32f, 0.96f}, 0.58f)) {
				model["parts"].push_back(MobJson{{"name", "part"}, {"parent", -1}, {"pivot", MobJson::array({0, 0, 0})},
					{"rotation", MobJson::array({0, 0, 0})}, {"cubes", MobJson::array()}});
				modified = true;
			}
			y += 31.0f;
			for (size_t part_index = 0; part_index < model["parts"].size(); ++part_index) {
				if (!model["parts"][part_index].is_object()) continue;
				MobJson& part = model["parts"][part_index];
				if (!part.contains("pivot") || !part["pivot"].is_array() || part["pivot"].size() != 3) part["pivot"] = MobJson::array({0, 0, 0});
				if (!part.contains("rotation") || !part["rotation"].is_array() || part["rotation"].size() != 3) part["rotation"] = MobJson::array({0, 0, 0});
				if (!part.contains("cubes") || !part["cubes"].is_array()) part["cubes"] = MobJson::array();
				std::string part_name = part.contains("name") && part["name"].is_string()
					? part["name"].get<std::string>() : std::string("part");
				string_field("model_part_" + std::to_string(part_index), "Part name", part_name);
				if (!part.contains("name") || !part["name"].is_string() || part["name"].get<std::string>() != part_name) { part["name"] = part_name; modified = true; }
				int parent = -1;
				if (part.contains("parent") && part["parent"].is_number_integer() && part["parent"] >= 0 && part["parent"] < part_index)
					parent = part["parent"].get<int>();
				if (!part.contains("parent") || !part["parent"].is_number_integer() || part["parent"] != parent) { part["parent"] = parent; modified = true; }
				if (ui.slider_int("mob_model_parent_" + std::to_string(part_index), "Parent part (-1 = root)", parent, -1, static_cast<int>(part_index) - 1, x, y, width)) {
					part["parent"] = parent;
					modified = true;
				}
				vector3_field("model_pivot_" + std::to_string(part_index), "Pivot (pixels)", part, "pivot", -256.0f, 256.0f, 1.0f, 0);
				vector3_field("model_rotation_" + std::to_string(part_index), "Rotation (radians)", part, "rotation", -6.28f, 6.28f, 0.1f, 2);
				if (part["cubes"].size() < 128 && ui.button("+ Add cube", {x, y, width, 24.0f}, false, {0.18f, 0.42f, 0.32f, 0.96f}, 0.56f)) {
					part["cubes"].push_back(MobJson{{"origin", MobJson::array({-4, 0, -4})}, {"size", MobJson::array({8, 8, 8})}, {"uv", MobJson::array({0, 0})}});
					modified = true;
				}
				y += 28.0f;
				for (size_t cube_index = 0; cube_index < part["cubes"].size(); ++cube_index) {
					if (!part["cubes"][cube_index].is_object()) continue;
					MobJson& cube = part["cubes"][cube_index];
					if (!cube.contains("origin") || !cube["origin"].is_array() || cube["origin"].size() != 3) cube["origin"] = MobJson::array({0, 0, 0});
					if (!cube.contains("size") || !cube["size"].is_array() || cube["size"].size() != 3) cube["size"] = MobJson::array({1, 1, 1});
					if (!cube.contains("uv") || !cube["uv"].is_array() || cube["uv"].size() != 2) cube["uv"] = MobJson::array({0, 0});
					vector3_field("model_origin_" + std::to_string(part_index) + "_" + std::to_string(cube_index), "Cube origin (pixels)", cube, "origin", -256.0f, 256.0f, 1.0f, 0);
					vector3_field("model_size_" + std::to_string(part_index) + "_" + std::to_string(cube_index), "Cube size (pixels)", cube, "size", 0.1f, 256.0f, 1.0f, 1);
					for (int uv_axis = 0; uv_axis < 2; ++uv_axis) {
						float uv = cube["uv"][uv_axis].is_number() ? cube["uv"][uv_axis].get<float>() : 0.0f;
						if (!std::isfinite(uv) || uv < 0.0f || uv > 4096.0f) uv = 0.0f;
						if (ui.slider_float("mob_model_uv_" + std::to_string(part_index) + "_" + std::to_string(cube_index) + "_" + std::to_string(uv_axis),
							uv_axis == 0 ? "UV origin U" : "UV origin V", uv, 0.0f, 4096.0f, 1.0f, 0, x, y, width)) {
							cube["uv"][uv_axis] = uv;
							modified = true;
						}
					}
					MobJson faces = cube.contains("faces") && cube["faces"].is_object() ? cube["faces"] : MobJson::object();
					bool faces_modified = false;
					const char* face_keys[] = {"front", "back", "right", "left", "top", "bottom"};
					const char* face_labels[] = {"Front", "Back", "Right", "Left", "Top", "Bottom"};
					const float size_x = cube["size"][0].is_number() ? std::max(0.1f, cube["size"][0].get<float>()) : 1.0f;
					const float size_y = cube["size"][1].is_number() ? std::max(0.1f, cube["size"][1].get<float>()) : 1.0f;
					const float size_z = cube["size"][2].is_number() ? std::max(0.1f, cube["size"][2].get<float>()) : 1.0f;
					const float face_widths[] = {size_x, size_x, size_z, size_z, size_x, size_x};
					const float face_heights[] = {size_y, size_y, size_y, size_y, size_z, size_z};
					for (size_t face_index = 0; face_index < 6; ++face_index) {
						bool enabled = faces.contains(face_keys[face_index]) && faces[face_keys[face_index]].is_object();
						if (ui.toggle(std::string("Custom UV: ") + face_labels[face_index], enabled, x, y, width,
							"Use an independent atlas rectangle for this cube face")) {
							faces_modified = true;
						if (enabled) faces[face_keys[face_index]] = MobJson{{"uv", MobJson::array({0, 0})},
							{"size", MobJson::array({std::min(face_widths[face_index], 64.0f), std::min(face_heights[face_index], static_cast<float>(expected_texture_height))})},
							{"rotation", 0}, {"mirror_x", false}, {"mirror_y", false}};
						else faces.erase(face_keys[face_index]);
					}
					if (!enabled) continue;
					MobJson& face = faces[face_keys[face_index]];
					if (!face.contains("uv") || !face["uv"].is_array() || face["uv"].size() != 2)
						face["uv"] = MobJson::array({0, 0});
					if (!face.contains("size") || !face["size"].is_array() || face["size"].size() != 2)
						face["size"] = MobJson::array({std::min(face_widths[face_index], 64.0f), std::min(face_heights[face_index], static_cast<float>(expected_texture_height))});
					for (int component = 0; component < 2; ++component) {
						const float atlas_extent = component == 0 ? 64.0f : static_cast<float>(expected_texture_height);
						const char* origin_labels[] = {"Face UV U", "Face UV V"};
						const char* size_labels[] = {"Face UV width", "Face UV height"};
						float face_size = face["size"][component].is_number() ? face["size"][component].get<float>() : 1.0f;
						if (!std::isfinite(face_size)) face_size = 1.0f;
						face_size = std::clamp(face_size, 0.1f, atlas_extent);
						float origin = face["uv"][component].is_number() ? face["uv"][component].get<float>() : 0.0f;
						if (!std::isfinite(origin)) origin = 0.0f;
						origin = std::clamp(origin, 0.0f, atlas_extent - face_size);
						if (!face["size"][component].is_number() || face["size"][component].get<float>() != face_size ||
							!face["uv"][component].is_number() || face["uv"][component].get<float>() != origin) {
							face["size"][component] = face_size;
							face["uv"][component] = origin;
							faces_modified = true;
						}
						if (ui.slider_float("mob_face_uv_origin_" + std::to_string(part_index) + "_" + std::to_string(cube_index) + "_" + std::to_string(face_index) + "_" + std::to_string(component),
							std::string(face_labels[face_index]) + " " + origin_labels[component], origin, 0.0f, atlas_extent - face_size, 1.0f, 0, x, y, width)) {
							face["uv"][component] = origin;
							faces_modified = true;
						}
						const float max_face_size = std::max(0.1f, atlas_extent - origin);
						if (ui.slider_float("mob_face_uv_size_" + std::to_string(part_index) + "_" + std::to_string(cube_index) + "_" + std::to_string(face_index) + "_" + std::to_string(component),
							std::string(face_labels[face_index]) + " " + size_labels[component], face_size, 0.1f, max_face_size, 1.0f, 1, x, y, width)) {
							face["size"][component] = face_size;
							faces_modified = true;
						}
					}
					int rotation = face.contains("rotation") && face["rotation"].is_number_integer() ? face["rotation"].get<int>() : 0;
					rotation = std::clamp(rotation, 0, 3);
					if (!face.contains("rotation") || !face["rotation"].is_number_integer() || face["rotation"].get<int>() != rotation) {
						face["rotation"] = rotation;
						faces_modified = true;
					}
					if (ui.slider_int("mob_face_uv_rotation_" + std::to_string(part_index) + "_" + std::to_string(cube_index) + "_" + std::to_string(face_index),
						std::string(face_labels[face_index]) + " rotation (quarter turns)", rotation, 0, 3, x, y, width)) {
						face["rotation"] = rotation;
						faces_modified = true;
					}
					for (const char* mirror_key : {"mirror_x", "mirror_y"}) {
						bool mirrored = face.contains(mirror_key) && face[mirror_key].is_boolean() && face[mirror_key].get<bool>();
						if (!face.contains(mirror_key) || !face[mirror_key].is_boolean()) {
							face[mirror_key] = mirrored;
							faces_modified = true;
						}
						if (ui.toggle(std::string(face_labels[face_index]) + (std::string(mirror_key) == "mirror_x" ? " mirror X" : " mirror Y"), mirrored, x, y, width)) {
							face[mirror_key] = mirrored;
							faces_modified = true;
						}
					}
				}
				if (faces_modified) {
					if (faces.empty()) cube.erase("faces");
					else cube["faces"] = std::move(faces);
					modified = true;
				}
				if (part["cubes"].size() < 128 && ui.button("Duplicate cube", {x, y, width, 22.0f}, false, {0.18f, 0.34f, 0.50f, 0.96f}, 0.54f)) {
						MobJson duplicate = cube;
						part["cubes"].insert(part["cubes"].begin() + static_cast<MobJson::difference_type>(cube_index + 1), std::move(duplicate));
						modified = true;
						break;
					}
					y += 25.0f;
					if (ui.button("Remove cube", {x, y, width, 22.0f}, false, {0.58f, 0.22f, 0.20f, 0.96f}, 0.54f)) {
						part["cubes"].erase(part["cubes"].begin() + static_cast<MobJson::difference_type>(cube_index));
						modified = true;
						break;
					}
					y += 26.0f;
				}
				if (ui.button("Remove part", {x, y, width, 22.0f}, false, {0.58f, 0.22f, 0.20f, 0.96f}, 0.54f)) {
					const int removed_parent = part.contains("parent") && part["parent"].is_number_integer()
						? part["parent"].get<int>() : -1;
					for (size_t child_index = 0; child_index < model["parts"].size(); ++child_index) {
						if (child_index == part_index || !model["parts"][child_index].is_object()) continue;
						const MobJson& child = model["parts"][child_index];
						int child_parent = child.contains("parent") && child["parent"].is_number_integer() &&
							child["parent"] >= -1 && child["parent"] < model["parts"].size()
							? child["parent"].get<int>() : -1;
						if (child_parent == static_cast<int>(part_index)) child_parent = removed_parent;
						if (child_parent > static_cast<int>(part_index)) --child_parent;
						model["parts"][child_index]["parent"] = child_parent;
					}
					model["parts"].erase(model["parts"].begin() + static_cast<MobJson::difference_type>(part_index));
					modified = true;
					break;
				}
				y += 27.0f;
			}
		}
	} else if (active_section_ == "Animations") {
		MobJson& animations = nested(config, "animations");
		if (!animations.contains("clips") || !animations["clips"].is_array()) animations["clips"] = MobJson::array();
		ui.section_header("ANIMATION CLIPS", x, y, width);
		renderer.draw_text(x, y, "Authoring stores per-part keyframes; playback is not connected to the game renderer yet.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.56f);
		y += 30.0f;
		if (animations["clips"].size() < 64 && ui.button("+ Add clip", {x, y, width, 28.0f}, false, {0.18f, 0.48f, 0.70f, 0.96f}, 0.62f)) {
			animations["clips"].push_back(MobJson{{"name", "custom"}, {"fps", 20}, {"duration_frames", 20},
				{"loop", true}, {"interpolation", "linear"}, {"keyframes", MobJson::array()}});
			modified = true;
		}
		y += 34.0f;
		const std::vector<std::string> interpolation_values{"linear", "ease_in", "ease_out", "ease_in_out", "step"};
		const std::vector<std::string> interpolation_labels{"Linear", "Ease in", "Ease out", "Ease in/out", "Step"};
		for (size_t i = 0; i < animations["clips"].size(); ++i) {
			MobJson& clip = animations["clips"][i];
			if (!clip.is_object()) continue;
			const std::string clip_key = "mob_" + current->id + "_anim_" + std::to_string(i);
			std::string clip_name = clip.value("name", std::string("custom"));
			string_field("clip_" + std::to_string(i), "Clip name", clip_name);
			if (clip.value("name", std::string{}) != clip_name) { clip["name"] = clip_name; modified = true; }
			int fps = clip.contains("fps") && clip["fps"].is_number_integer() ? clip["fps"].get<int>() : 20;
			if (ui.slider_int(clip_key + "_fps", "FPS", fps, 1, 120, x, y, width)) { clip["fps"] = fps; modified = true; }
			int duration = clip.contains("duration_frames") && clip["duration_frames"].is_number_integer()
				? clip["duration_frames"].get<int>() : 20;
			if (!clip.contains("duration_frames") || !clip["duration_frames"].is_number_integer()) { clip["duration_frames"] = duration; modified = true; }
			if (ui.slider_int(clip_key + "_duration", "Duration (frames)", duration, 1, 10000, x, y, width)) { clip["duration_frames"] = duration; modified = true; }
			bool loop = clip.contains("loop") && clip["loop"].is_boolean() ? clip["loop"].get<bool>() : true;
			if (ui.toggle("Loop clip", loop, x, y, width)) { clip["loop"] = loop; modified = true; }
			std::string interpolation = clip.value("interpolation", std::string("linear"));
			if (!clip.contains("interpolation") || !clip["interpolation"].is_string()) { clip["interpolation"] = interpolation; modified = true; }
			auto interpolation_it = std::find(interpolation_values.begin(), interpolation_values.end(), interpolation);
			int interpolation_index = interpolation_it == interpolation_values.end() ? 0 : static_cast<int>(std::distance(interpolation_values.begin(), interpolation_it));
			if (ui.enum_row("Default interpolation", interpolation_index, interpolation_labels, x, y, width)) {
				clip["interpolation"] = interpolation_values[size_t(interpolation_index)];
				modified = true;
			}
			if (!clip.contains("keyframes") || !clip["keyframes"].is_array()) clip["keyframes"] = MobJson::array();
			if (clip["keyframes"].size() < 1024 && ui.button("+ Add keyframe", {x, y, width, 24.0f}, false, {0.18f, 0.42f, 0.54f, 0.96f}, 0.56f)) {
				std::string part_name = "body";
				if (config.contains("model") && config["model"].is_object() && config["model"].contains("parts") &&
					config["model"]["parts"].is_array() && !config["model"]["parts"].empty() &&
					config["model"]["parts"][0].is_object() && config["model"]["parts"][0].contains("name") &&
					config["model"]["parts"][0]["name"].is_string())
					part_name = config["model"]["parts"][0]["name"].get<std::string>();
				clip["keyframes"].push_back(MobJson{{"part", part_name}, {"frame", 0}, {"position", MobJson::array({0, 0, 0})},
					{"rotation", MobJson::array({0, 0, 0})}, {"scale", MobJson::array({1, 1, 1})}, {"interpolation", interpolation}});
				modified = true;
			}
			y += 28.0f;
			for (size_t key_index = 0; key_index < clip["keyframes"].size(); ++key_index) {
				MobJson& keyframe = clip["keyframes"][key_index];
				if (!keyframe.is_object()) continue;
				const std::string key_key = clip_key + "_key_" + std::to_string(key_index);
				std::string part_name = keyframe.value("part", std::string("body"));
				if (ui.text_field(key_key + "_part", "Part name", part_name, x, y, width, "Model part targeted by this keyframe", false)) {
					keyframe["part"] = part_name;
					modified = true;
				}
				int frame = keyframe.contains("frame") && keyframe["frame"].is_number_integer() ? keyframe["frame"].get<int>() : 0;
				frame = std::clamp(frame, 0, std::max(1, duration));
				if (ui.slider_int(key_key + "_frame", "Frame", frame, 0, std::max(1, duration), x, y, width)) {
					keyframe["frame"] = frame;
					modified = true;
				}
				auto animation_vector = [&](const char* field, const char* label, float default_component, float minimum, float maximum) {
					MobJson value = keyframe.contains(field) ? keyframe[field] : MobJson::array({default_component, default_component, default_component});
					if (!value.is_array() || value.size() != 3) value = MobJson::array({default_component, default_component, default_component});
					const char* axes[] = {"X", "Y", "Z"};
					bool changed = !keyframe.contains(field) || keyframe[field] != value;
					for (int axis = 0; axis < 3; ++axis) {
						float component = value[axis].is_number() ? value[axis].get<float>() : default_component;
						if (!std::isfinite(component)) component = default_component;
						component = std::clamp(component, minimum, maximum);
						if (!value[axis].is_number() || value[axis].get<float>() != component) { value[axis] = component; changed = true; }
						if (ui.slider_float(key_key + "_" + field + "_" + axes[axis], std::string(label) + " " + axes[axis],
							component, minimum, maximum, 0.1f, 2, x, y, width)) {
							value[axis] = component;
							changed = true;
						}
					}
					if (changed) { keyframe[field] = value; modified = true; }
				};
				animation_vector("position", "Position (model units)", 0.0f, -256.0f, 256.0f);
				animation_vector("rotation", "Rotation (radians)", 0.0f, -6.28f, 6.28f);
				animation_vector("scale", "Scale", 1.0f, 0.01f, 16.0f);
				std::string key_interpolation = keyframe.value("interpolation", interpolation);
			auto key_interpolation_it = std::find(interpolation_values.begin(), interpolation_values.end(), key_interpolation);
			int key_interpolation_index = key_interpolation_it == interpolation_values.end() ? interpolation_index : static_cast<int>(std::distance(interpolation_values.begin(), key_interpolation_it));
			if (ui.enum_row("Keyframe interpolation", key_interpolation_index, interpolation_labels, x, y, width)) {
				keyframe["interpolation"] = interpolation_values[size_t(key_interpolation_index)];
				modified = true;
			}
				if (ui.button("Remove keyframe", {x, y, width, 22.0f}, false, {0.58f, 0.22f, 0.20f, 0.96f}, 0.54f)) {
					clip["keyframes"].erase(clip["keyframes"].begin() + static_cast<MobJson::difference_type>(key_index));
					modified = true;
					break;
				}
				y += 25.0f;
			}
			if (ui.button("Remove clip", {x, y, width, 26.0f}, false, {0.62f, 0.22f, 0.22f, 0.96f}, 0.62f)) {
				animations["clips"].erase(animations["clips"].begin() + static_cast<MobJson::difference_type>(i));
				modified = true;
				break;
			}
			y += 31.0f;
		}
	} else if (active_section_ == "Audio") {
		MobJson& sounds = nested(config, "sounds");
		ui.section_header("AUDIO REFERENCES", x, y, width);
		renderer.draw_text(x, y, "WAV paths are relative to assets; ambient, step, attack, hurt, death and feeding events play in runtime.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.58f);
		y += 30.0f;
		static const std::vector<std::string> sound_keys{"ambient", "step", "hurt", "attack", "death", "interaction"};
		for (const auto& key : sound_keys) {
			std::string value = sounds.value(key, std::string{});
			string_field("sound_" + key, key, value, false);
			if (sounds.value(key, std::string{}) != value) { sounds[key] = value; modified = true; }
			if (ui.button("Import WAV for " + key, {x, y, width, 25.0f}, false,
				{0.16f, 0.48f, 0.34f, 0.98f}, 0.58f, "Copy a WAV into this mob's assets/audio/mobs folder")) {
				const fs::path source = choose_wav_file();
				if (!source.empty()) {
					const std::string extension = lower(source.extension().string());
					if (extension != ".wav") {
						if (toast) toast("Only WAV files can be imported", {0.72f, 0.25f, 0.20f, 0.96f});
					} else {
						const fs::path assets_root = fs::path(mobs.root_dir()).parent_path().parent_path();
						const fs::path destination_dir = assets_root / "audio" / "mobs" / current->id;
						std::error_code import_error;
						fs::create_directories(destination_dir, import_error);
						fs::path destination = destination_dir / source.filename();
						const std::string stem = source.stem().string();
						const std::string ext = source.extension().string();
						for (int suffix = 1; !import_error && fs::exists(destination, import_error) && !import_error; ++suffix)
							destination = destination_dir / (stem + "_" + std::to_string(suffix) + ext);
						if (!import_error) fs::copy_file(source, destination, fs::copy_options::none, import_error);
						if (import_error) {
							if (toast) toast("Could not import WAV: " + import_error.message(), {0.72f, 0.25f, 0.20f, 0.96f});
						} else {
							value = path_to_utf8(fs::path("audio") / "mobs" / current->id / destination.filename());
							sounds[key] = value;
							modified = true;
							if (toast) toast("WAV imported for " + key, {0.18f, 0.56f, 0.38f, 0.96f});
						}
					}
				}
			}
		}
		MobJson& ambient_settings = nested(sounds, "ambient_settings");
		ui.section_header("AMBIENT SOUND SETTINGS", x, y, width);
		renderer.draw_text(x, y, "Controls apply to configured ambient WAVs and existing built-in animal sounds.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.52f);
		y += 22.0f;
		float_field("ambient_volume", "Volume", ambient_settings, "volume", 0.0f, 1.0f, 0.05f, 2);
		float_field("ambient_distance", "Audibility distance", ambient_settings, "audibility_distance", 0.0f, 256.0f, 1.0f, 0);
		float_field("ambient_interval_min", "Minimum interval (s)", ambient_settings, "interval_min_seconds", 0.1f, 3600.0f, 0.5f, 1);
		float_field("ambient_interval_max", "Maximum interval (s)", ambient_settings, "interval_max_seconds", 0.1f, 3600.0f, 0.5f, 1);
		float_field("ambient_chance", "Playback chance", ambient_settings, "chance", 0.0f, 1.0f, 0.05f, 2);
		const double interval_min = ambient_settings.contains("interval_min_seconds") && ambient_settings["interval_min_seconds"].is_number()
			? ambient_settings["interval_min_seconds"].get<double>() : 7.0;
		const double interval_max = ambient_settings.contains("interval_max_seconds") && ambient_settings["interval_max_seconds"].is_number()
			? ambient_settings["interval_max_seconds"].get<double>() : 17.0;
		if (interval_min > interval_max) {
			ambient_settings["interval_max_seconds"] = interval_min;
			modified = true;
		}
	} else if (active_section_ == "Persistence") {
		MobJson& persistence = nested(config, "persistence");
		ui.section_header("PERSISTENCE & DESPAWN", x, y, width);
		bool_field("Persistent entity", persistence, "persistent"); bool_field("Enable despawn", persistence, "despawn_enabled");
		float_field("despawn_distance", "Despawn distance", persistence, "despawn_distance", 0.0f, 2048.0f, 1.0f, 0);
		float_field("max_lifetime", "Maximum lifetime (s)", persistence, "max_lifetime_seconds", 0.0f, 604800.0f, 60.0f, 0);
		int_field("persist_population", "Population limit", persistence, "population_limit", 0, 10000);
		bool_field("Save AI state", persistence, "save_ai_state"); bool_field("Save health", persistence, "save_health");
		bool_field("Save inventory", persistence, "save_inventory"); bool_field("Save transform", persistence, "save_transform");
		bool_field("Save growth state", persistence, "save_growth_state");
		renderer.draw_text(x, y + 4.0f, "Runtime applies persistence, despawn, lifetime, health and active AI settings.", {0.72f, 0.84f, 0.90f, 1.0f}, 0.52f);
		y += 20.0f;
		renderer.draw_text(x, y + 4.0f, "Inventory/growth and population flags are data-only; transform is always saved.", {0.80f, 0.68f, 0.48f, 1.0f}, 0.52f);
		y += 22.0f;
	}

	if (modified) {
		mobs.mark_dirty(*current);
		selected_id_ = current->id;
	}
	const float content_height = y - y_start + 24.0f;
	ui.pop_clip();
	ui.draw_scrollbar(properties, content_height, detail_scroll_);

	if (ui.is_hovered({area.x, area.y, area.w, area.h}) && !ui.hover_hint().empty()) {
		const float hint_y = area.y + area.h - 22.0f;
		renderer.draw_text(area.x + 8.0f, hint_y, ui.hover_hint(), {0.72f, 0.84f, 0.96f, 1.0f}, 0.58f);
	}
}

} // namespace studio

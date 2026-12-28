#include "std_include.hpp"

#include "settings_menu.hpp"
#include "comp/game/game.hpp"
#include "comp/settings.hpp"

namespace comp::settings_menu
{
	namespace
	{
		const ImVec4 LATER{ 1.0f, 0.72f, 0.25f, 1.0f }, WRONG{ 1.0f, 0.42f, 0.38f, 1.0f };

		bool s_not_written = false;

		void apply(settings::option& o) {
			s_not_written = !settings::changed(o);
		}

		// Whether another option leaves this one without effect.
		bool idle(const size_t id)
		{
			using namespace settings;
			switch (id)
			{
			case merge_track: return !on(whole_track);
			case smooth_angle: return !on(smooth_normals);
			case hud_corners: return !on(correct_aspect);
			case music_volume: return !on(music);
			case keep_game_ui: return !on(suppress_game_raster);
			case remix_dll: return !on(remix);
			case albedo_stage: return !on(ffp);
			case auto_capture: return !on(diagnostics);
			default: return id >= weather_fade && id <= storm_japan && !on(weather);
			}
		}

		bool is_storm(const size_t id) {
			return id >= settings::storm_usa && id <= settings::storm_japan;
		}

		bool is_stretch(const std::string& words)
		{
			float from = 0.0f, to = 0.0f;
			return words.empty() || (sscanf_s(words.c_str(), "%f-%f", &from, &to) == 2 && from >= 0.0f && to <= 100.0f && from < to);
		}

		void control(settings::option& o)
		{
			ImGui::SetNextItemWidth(-FLT_MIN);
			switch (o.type)
			{
			case settings::kind::toggle:
				if (bool is_on = o.on(); ImGui::Checkbox("##value", &is_on)) {
					o.value = is_on ? 1.0f : 0.0f;
					apply(o);
				}
				break;

			case settings::kind::whole:
			{
				int n = static_cast<int>(o.value);
				if (o.choices)
				{
					if (ImGui::Combo("##value", &n, o.choices)) {
						o.value = static_cast<float>(n);
						apply(o);
					}
					break;
				}
				if (ImGui::SliderInt("##value", &n, static_cast<int>(o.from), static_cast<int>(o.to), "%d", ImGuiSliderFlags_AlwaysClamp)) {
					o.value = static_cast<float>(n);
				}
				if (ImGui::IsItemDeactivatedAfterEdit()) {
					apply(o);
				}
				break;
			}

			case settings::kind::number:
				ImGui::SliderFloat("##value", &o.value, o.from, o.to, o.format, ImGuiSliderFlags_AlwaysClamp);
				if (ImGui::IsItemDeactivatedAfterEdit()) {
					apply(o);
				}
				break;

			case settings::kind::text:
			{
				static std::string typed;
				char text[256]{};
				strncpy_s(text, o.words.c_str(), _TRUNCATE);
				if (ImGui::InputText("##value", text, sizeof(text))) {
					typed = text;
				}
				if (ImGui::IsItemDeactivatedAfterEdit()) {
					o.words = typed;
					apply(o);
				}
				break;
			}
			}
		}

		std::string standard_of(const settings::option& o)
		{
			switch (o.type)
			{
			case settings::kind::toggle: return o.standard != 0.0f ? "on" : "off";
			case settings::kind::text: return *o.standard_text ? o.standard_text : "empty";
			case settings::kind::number: return std::vformat("{:g}", std::make_format_args(o.standard));
			default: break;
			}
			const char* name = o.choices;
			for (int i = 0; name && i < static_cast<int>(o.standard); ++i) {
				name += strlen(name) + 1;
			}
			return name ? name : std::format("{:.0f}", o.standard);
		}

		void about(settings::option& o)
		{
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip())
			{
				ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
				if (*o.help) {
					ImGui::TextUnformatted(o.help);
				}
				ImGui::TextDisabled("[%s] %s, normally %s. Right-click to go back to that.", o.section, o.key, standard_of(o).c_str());
				ImGui::PopTextWrapPos();
				ImGui::EndTooltip();
			}
			if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
				settings::restore(o);
			}
		}

		void row(settings::option& o, const size_t id)
		{
			ImGui::PushID(static_cast<int>(id));
			ImGui::TableNextRow();
			ImGui::BeginDisabled(idle(id));

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(o.label);
			about(o);

			ImGui::TableNextColumn();
			control(o);
			about(o);
			ImGui::EndDisabled();

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (is_storm(id) && !is_stretch(o.words)) {
				ImGui::TextColored(WRONG, "such as 40-70");
			}
			else if (o.waits_for_restart()) {
				ImGui::TextColored(LATER, "after a restart");
			}
			else if (o.effect == settings::takes::restart) {
				ImGui::TextDisabled("needs a restart");
			}
			else if (o.effect == settings::takes::next_race) {
				ImGui::TextDisabled("from the next race");
			}
			ImGui::PopID();
		}

		using read_keyboard = void(__cdecl*)();
		read_keyboard s_read_keyboard = nullptr;

		void __cdecl hk_read_keyboard()
		{
			void*** const device = *reinterpret_cast<void****>(game::rebase(game::ADDR_keyboard));
			if (!shared::globals::imgui_menu_open || !shared::globals::imgui_wants_text_input || !device) {
				return s_read_keyboard();
			}

			// What is typed is thrown away, and what was held is let go.
			using get_data = HRESULT(__stdcall*)(void*, DWORD, void*, DWORD*, DWORD);
			DWORD all = INFINITE;
			reinterpret_cast<get_data>((*device)[10])(device, 16, nullptr, &all, 0);
			memset(reinterpret_cast<void*>(game::rebase(game::ADDR_keysDown)), 0, 256);
			memset(reinterpret_cast<void*>(game::rebase(game::ADDR_keysRepeated)), 0, 256);
		}
	}

	void install()
	{
		const auto at = reinterpret_cast<void*>(game::rebase(game::ADDR_ReadKeyboard));
		if (MH_CreateHook(at, hk_read_keyboard, reinterpret_cast<void**>(&s_read_keyboard)) != MH_OK) {
			shared::common::log("IgnMenu", "failed to hook the keyboard - the game hears what is typed into the menu",
				shared::common::LOG_TYPE::LOG_TYPE_WARN, true);
		}
	}

	void draw()
	{
		const auto options = settings::all();
		if (std::ranges::any_of(options, &settings::option::waits_for_restart)) {
			ImGui::TextColored(LATER, "Some changes show after the game was started again.");
		}
		else {
			ImGui::TextDisabled("Changes are kept in remix-comp-proxy.ini. Point at a line to read more.");
		}
		if (s_not_written) {
			ImGui::TextColored(WRONG, "remix-comp-proxy.ini cannot be written. Changes last until the game is closed.");
		}
		ImGui::Spacing();

		for (size_t first = 0; first < options.size(); )
		{
			size_t end = first;
			while (end < options.size() && !strcmp(options[end].group, options[first].group)) {
				++end;
			}
			const bool plain = strcmp(options[first].group, options[settings::suppress_world_raster].group) != 0
				&& strcmp(options[first].group, options[settings::remix].group) != 0;
			if (ImGui::CollapsingHeader(options[first].group, plain ? ImGuiTreeNodeFlags_DefaultOpen : 0)
				&& ImGui::BeginTable(options[first].group, 3))
			{
				ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.40f);
				ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.36f);
				ImGui::TableSetupColumn("note", ImGuiTableColumnFlags_WidthStretch, 0.24f);
				for (size_t i = first; i < end; ++i) {
					row(options[i], i);
				}
				ImGui::EndTable();
			}
			first = end;
		}

		ImGui::Spacing();
		if (ImGui::Button("Put everything back to normal")) {
			ImGui::OpenPopup("back");
		}
		if (ImGui::BeginPopup("back"))
		{
			ImGui::TextUnformatted("All options, also those further down?");
			if (ImGui::Button("Yes"))
			{
				for (auto& o : options) {
					settings::restore(o);
				}
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("No")) {
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}
}

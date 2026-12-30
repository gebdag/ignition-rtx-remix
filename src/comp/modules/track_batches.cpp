#include "std_include.hpp"

#include "ignition_inject.hpp"
#include "../game/aerial.hpp"
#include "../game/remix_hash.hpp"
#include "../game/weather.hpp"
#include "comp/settings.hpp"

namespace comp
{
	bool ignition_inject::merging() {
		return s_is_race && settings::on(settings::whole_track) && settings::on(settings::merge_track);
	}

	bool ignition_inject::may_merge(const game::ign_object* obj) const
	{
		return merging() && game::object_is_ground(obj) && !m_strays.contains(obj) && !m_shifting.contains(obj->mesh)
			&& !game::aerial::is(obj->mesh) && !game::weather::is_drops(obj->mesh) && !game::weather::is_bolt(obj->mesh);
	}

	bool ignition_inject::still(const game::ign_mesh* mesh, const mesh_part& part) const
	{
		return part.textured && part.tile != NO_TILE ? !m_moving_tiles.contains({ part.tex_sel, part.tile })
			: !m_moving_parts.contains({ mesh, part.textured, part.textured ? part.tex_sel : static_cast<int32_t>(part.colour) });
	}

	// The game makes water flow by giving faces another part of the texture every few frames. Nothing in a level says which faces
	// those are, but the first change gives both frames away, and with them everything else that shows either.
	void ignition_inject::learn_motion(const game::ign_mesh* mesh, mesh_geometry& now, const mesh_geometry& before)
	{
		if (!now.track) {
			return;
		}
		if (!before.signature) {
			m_batches_dirty = true;         // filled again for another reason
			return;
		}
		if (now.shape != before.shape) {
			m_batches_dirty = m_shifting.insert(mesh).second || m_batches_dirty;
			return;
		}

		const auto moves = [&](const mesh_part& part)
		{
			if (!still(mesh, part)) {
				return;
			}
			if (part.textured && part.tile != NO_TILE) {
				m_moving_tiles.insert({ part.tex_sel, part.tile });
			}
			else {
				m_moving_parts.insert({ mesh, part.textured, part.textured ? part.tex_sel : static_cast<int32_t>(part.colour) });
			}
			m_batches_dirty = true;
		};
		for (const auto& old : before.parts)
		{
			const auto same = std::ranges::find_if(now.parts, [&](const mesh_part& p) { return key_of(p) == key_of(old); });
			if (same != now.parts.end() && same->triangle_count == old.triangle_count
				&& !memcmp(&now.vertices[same->first_triangle * 3], &before.vertices[old.first_triangle * 3], old.triangle_count * 3 * sizeof(ffp_vertex))) {
				same->merged = old.merged;
				same->named = old.named;
			}
			else {
				moves(old);
			}
		}
		for (const auto& part : now.parts)
		{
			if (std::ranges::none_of(before.parts, [&](const mesh_part& p) { return key_of(p) == key_of(part); })) {
				moves(part);
			}
		}
	}

	// The hashes of all draws that the installed mods have something for.
	const std::unordered_set<uint64_t>& ignition_inject::names_in_mods()
	{
		static const auto names = [] {
			auto found = game::remix_hash::named_in(std::filesystem::path(shared::globals::root_path) / "rtx-remix" / "mods");
			shared::common::log("Ignition", std::format("installed mods replace {} meshes", found.size()),
				shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
			return found;
		}();
		return names;
	}

	// Whether an installed mod has something for this draw, which it can only get when it is not joined to others.
	bool ignition_inject::named_by_a_mod(const mesh_geometry& geo, const mesh_part& part)
	{
		const auto& names = names_in_mods();
		if (names.empty()) {
			return false;
		}

		uint64_t texture = 0;
		const uint32_t white = 0xFFFFFFFFu;
		game::tex_resolve why{};
		const int32_t id = part.textured ? game::resolve_texture_id(part.tex_sel, 0, why) : game::TEX_ID_INVALID;
		const auto page = m_texture_pages.find(id);
		if (id == game::TEX_ID_INVALID || page == m_texture_pages.end()) {
			texture = game::remix_hash::texture(&white, sizeof(white));
		}
		else if (const auto known = m_texture_hashes.find(texture_key(id, part.tile)); known != m_texture_hashes.end()) {
			texture = known->second;
		}
		else
		{
			const bool whole = part.tile == NO_TILE;
			const int32_t size = whole ? game::TEXTURE_SIZE : TILE_SIZE;
			const int32_t from = whole ? 0 : (part.tile / TILE_GRID * game::TEXTURE_SIZE + part.tile % TILE_GRID) * TILE_SIZE;
			std::vector<uint32_t> texels;
			texels.reserve(static_cast<size_t>(size) * size);
			for (int32_t y = 0; y < size; ++y) {
				for (int32_t x = 0; x < size; ++x) {
					texels.push_back(page->second.palette[page->second.pixels[static_cast<size_t>(from + y * game::TEXTURE_SIZE + x)]]);
				}
			}
			texture = game::remix_hash::texture(texels.data(), texels.size() * 4);
			m_texture_hashes[texture_key(id, part.tile)] = texture;
		}
		return names.contains(texture ^ game::remix_hash::geometry(&geo.vertices[part.first_triangle * 3], part.triangle_count * 3, sizeof(ffp_vertex)));
	}

	void ignition_inject::forget_batches()
	{
		for (auto& [key, geo] : m_batches) {
			if (geo.vertex_buffer) geo.vertex_buffer->Release();
		}
		m_batches.clear();
		m_merged.clear();
		m_strays.clear();
		m_shifting.clear();
		m_moving_tiles.clear();
		m_moving_parts.clear();
		m_texture_hashes.clear();
		m_batches_dirty = false;
		m_batch_builds = 0;
		for (auto& [mesh, geo] : m_geometry) {
			geo.track = false;
			for (auto& part : geo.parts) {
				part.merged = false;
				part.named = mesh_part::naming::unknown;
			}
		}
	}

	void ignition_inject::merge_track()
	{
		if (!merging())
		{
			if (!m_merged.empty()) {
				forget_batches();
			}
			return;
		}

		size_t known = 0;
		for (auto& inst : m_queue)
		{
			if (!inst.piece) {
				continue;
			}
			const auto it = m_merged.find(inst.piece);
			if (it == m_merged.end() || it->second.mesh != inst.piece->mesh) {
				m_batches_dirty = true;
			}
			else if (const auto& at = it->second.at; at[0] != inst.piece->pos_x || at[1] != inst.piece->pos_y || at[2] != inst.piece->pos_z)
			{
				m_strays.insert(inst.piece);
				m_batches_dirty = true;
			}
			else {
				++known;
				it->second.seen = m_submits;
			}
			if (m_strays.contains(inst.piece) || m_shifting.contains(inst.piece->mesh)) {
				inst.piece = nullptr;
			}
		}
		if (known < m_merged.size())
		{
			// Something was taken away. If it comes back it is drawn by itself.
			for (const auto& [object, piece] : m_merged) {
				if (piece.seen != m_submits) {
					m_strays.insert(object);
				}
			}
			m_batches_dirty = true;
		}

		if (m_batches_dirty) {
			build_batches();
		}
		D3DMATRIX as_is{};
		as_is._11 = as_is._22 = as_is._33 = as_is._44 = 1.0f;
		for (auto& [key, geo] : m_batches) {
			m_queue.push_back({ &geo, as_is, 0, false, true });
		}
	}

	void ignition_inject::build_batches()
	{
		m_batches_dirty = false;
		++m_batch_builds;

		// Always in the same order, so that a batch is the same draw to Remix each time the level is played.
		std::vector<const queued_instance*> pieces;
		for (const auto& inst : m_queue) {
			if (inst.piece) {
				pieces.push_back(&inst);
			}
		}
		std::ranges::sort(pieces, {}, [](const queued_instance* i) {
			return std::tuple{ i->piece->pos_x, i->piece->pos_z, i->piece->pos_y, i->piece->type, i->piece->mesh };
		});

		m_merged.clear();
		size_t parts = 0, moving = 0, kept = 0;
		std::map<batch_key, std::vector<ffp_vertex>> joined;
		for (const auto* inst : pieces)
		{
			const auto* o = inst->piece;
			m_merged[o] = { o->mesh, { o->pos_x, o->pos_y, o->pos_z }, m_submits };
			auto& geo = *inst->geometry;
			for (auto& part : geo.parts)
			{
				++parts;
				using enum mesh_part::naming;
				if (part.named == unknown) {
					part.named = named_by_a_mod(geo, part) ? yes : no;
				}
				const bool stays = still(o->mesh, part);
				part.merged = stays && part.named == no;
				moving += !stays;
				kept += stays && !part.merged;
				if (!part.merged) {
					continue;
				}
				auto& to = joined[key_of(part)];
				const auto from = geo.vertices.begin() + part.first_triangle * 3;
				for (auto v = from; v != from + part.triangle_count * 3; ++v)
				{
					to.push_back(*v);
					to.back().x += inst->world._41;
					to.back().y += inst->world._42;
					to.back().z += inst->world._43;
				}
			}
		}

		for (auto it = m_batches.begin(); it != m_batches.end(); )
		{
			if (joined.contains(it->first)) {
				++it;
				continue;
			}
			if (it->second.vertex_buffer) it->second.vertex_buffer->Release();
			it = m_batches.erase(it);
		}
		for (auto& [key, vertices] : joined)
		{
			auto& geo = m_batches[key];
			if (geo.vertices.size() == vertices.size() && !memcmp(geo.vertices.data(), vertices.data(), vertices.size() * sizeof(ffp_vertex))) {
				continue;                   // Remix keeps what it made of it
			}
			geo.vertices = std::move(vertices);
			geo.stale = true;
			geo.vertex_count = static_cast<uint32_t>(geo.vertices.size());
			geo.triangle_count = geo.vertex_count / 3;
			mesh_part part{};
			std::tie(part.material.blend, part.material.chroma_keyed, part.material.opacity, part.textured, part.tex_sel, part.tile, part.colour) = key;
			part.triangle_count = geo.triangle_count;
			geo.parts = { part };
		}

		// It takes a moment until every moving texture has moved, and nobody needs to read about all of it.
		if (m_batch_builds == 1 || m_batch_builds == 20 || m_batch_builds % 200 == 0) {
			shared::common::log("Ignition", std::format("merged {} track meshes: {} draw calls reduced to {}, {} not merged because of animated textures, {} because of mods (update {})",
				pieces.size(), parts, m_batches.size(), moving, kept, m_batch_builds), shared::common::LOG_TYPE::LOG_TYPE_DEFAULT, true);
		}
	}
}

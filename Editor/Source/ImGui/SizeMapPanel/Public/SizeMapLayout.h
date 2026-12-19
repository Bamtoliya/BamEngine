#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Editor::SizeMap
{
	struct NodeEntry
	{
		std::uint64_t id = 0;
		std::string key;
		std::string category = "Other";
		std::uint64_t selfBytes = 0;
		std::uint64_t transitiveBytes = 0;
		bool trackingSupported = false;
		std::vector<std::uint64_t> dependencies;
	};

	struct TreemapRect
	{
		std::uint64_t id = 0;
		std::string label;
		std::string category;
		std::uint64_t bytes = 0;
		float x = 0.0f;
		float y = 0.0f;
		float w = 0.0f;
		float h = 0.0f;
		float share = 0.0f;
	};

	// Cycle-safe transitive dependency aggregation: each node counts itself plus every unique reachable dependency once.
	inline void ComputeTransitiveSizes(std::vector<NodeEntry>& nodes)
	{
		std::unordered_map<std::uint64_t, std::size_t> idToIndex;
		idToIndex.reserve(nodes.size());
		for (std::size_t i = 0; i < nodes.size(); ++i)
			idToIndex[nodes[i].id] = i;

		std::vector<std::size_t> stack;
		std::unordered_set<std::uint64_t> visited;

		for (std::size_t root = 0; root < nodes.size(); ++root)
		{
			stack.clear();
			visited.clear();
			stack.push_back(root);
			visited.insert(nodes[root].id);

			std::uint64_t total = 0;
			while (!stack.empty())
			{
				const std::size_t current = stack.back();
				stack.pop_back();
				total += nodes[current].selfBytes;

				for (const std::uint64_t depId : nodes[current].dependencies)
				{
					if (!visited.insert(depId).second) continue;
					const auto it = idToIndex.find(depId);
					if (it != idToIndex.end())
						stack.push_back(it->second);
				}
			}
			nodes[root].transitiveBytes = total;
		}
	}

	inline std::string InferCategoryFromKey(const std::string& key)
	{
		auto endsWithCi = [&](const char* suffix)
		{
			const std::string s(suffix);
			if (key.size() < s.size()) return false;
			for (std::size_t i = 0; i < s.size(); ++i)
			{
				const char a = key[key.size() - s.size() + i];
				const char b = s[i];
				const char la = (a >= 'A' && a <= 'Z') ? static_cast<char>(a - 'A' + 'a') : a;
				const char lb = (b >= 'A' && b <= 'Z') ? static_cast<char>(b - 'A' + 'a') : b;
				if (la != lb) return false;
			}
			return true;
		};

		if (endsWithCi(".png") || endsWithCi(".dds") || endsWithCi(".tga") || endsWithCi(".hdr") || endsWithCi(".bamtex") || endsWithCi(".bamtex.json"))
			return "Texture";
		if (endsWithCi(".bammodel") || endsWithCi(".bammodel.json") || endsWithCi(".fbx") || endsWithCi(".obj") || endsWithCi(".gltf"))
			return "Mesh";
		if (endsWithCi(".bammat") || endsWithCi(".bammat.json") || endsWithCi(".bammaterial.json"))
			return "Material";
		if (endsWithCi(".hlsl") || endsWithCi(".hlsli") || endsWithCi(".bamshader.json"))
			return "Shader";
		if (endsWithCi(".wav") || endsWithCi(".ogg") || endsWithCi(".mp3"))
			return "Audio";
		if (endsWithCi(".bamprefab") || endsWithCi(".bamprefab.json") || endsWithCi(".prefab"))
			return "Prefab";
		if (endsWithCi(".bamscene") || endsWithCi(".bamscene.json"))
			return "Scene";
		return "Other";
	}

	// Bruls-Huizing-van Wijk squarified treemap layout.
	inline std::vector<TreemapRect> ComputeSquarifiedTreemap(std::span<const NodeEntry> entries,
		float x, float y, float w, float h, bool useTransitive = true)
	{
		std::vector<TreemapRect> result;
		if (entries.empty() || w <= 0.0f || h <= 0.0f) return result;

		struct Item
		{
			const NodeEntry* node = nullptr;
			std::uint64_t bytes = 0;
			double area = 0.0;
		};

		std::vector<Item> items;
		items.reserve(entries.size());
		std::uint64_t totalBytes = 0;
		for (const auto& entry : entries)
		{
			const std::uint64_t b = useTransitive ? entry.transitiveBytes : entry.selfBytes;
			if (b == 0) continue;
			items.push_back({ &entry, b, 0.0 });
			totalBytes += b;
		}
		if (items.empty() || totalBytes == 0) return result;

		std::sort(items.begin(), items.end(), [](const Item& a, const Item& b)
		{
			if (a.bytes != b.bytes) return a.bytes > b.bytes;
			return a.node->id < b.node->id;
		});

		const double totalArea = static_cast<double>(w) * static_cast<double>(h);
		for (auto& item : items)
			item.area = totalArea * (static_cast<double>(item.bytes) / static_cast<double>(totalBytes));

		const auto worstRatio = [](const std::vector<Item>& row, double side) -> double
		{
			if (row.empty() || side <= 0.0) return std::numeric_limits<double>::max();
			double sum = 0.0;
			double minA = std::numeric_limits<double>::max();
			double maxA = 0.0;
			for (const auto& it : row)
			{
				sum += it.area;
				minA = std::min(minA, it.area);
				maxA = std::max(maxA, it.area);
			}
			if (minA <= 0.0 || sum <= 0.0) return std::numeric_limits<double>::max();
			const double s2 = side * side;
			const double sum2 = sum * sum;
			return std::max((s2 * maxA) / sum2, sum2 / (s2 * minA));
		};

		double rx = x, ry = y, rw = w, rh = h;
		std::vector<Item> row;
		result.reserve(items.size());

		const auto layoutRow = [&]()
		{
			if (row.empty() || rw <= 0.0 || rh <= 0.0) return;
			double rowArea = 0.0;
			for (const auto& it : row) rowArea += it.area;

			const bool verticalSplit = rw >= rh;
			if (verticalSplit)
			{
				const double colW = std::min(rw, rowArea / rh);
				double cy = ry;
				for (std::size_t i = 0; i < row.size(); ++i)
				{
					const double ch = (i + 1 == row.size()) ? (ry + rh - cy) : (colW > 0.0 ? row[i].area / colW : 0.0);
					result.push_back({ row[i].node->id, row[i].node->key, row[i].node->category, row[i].bytes,
						static_cast<float>(rx), static_cast<float>(cy),
						static_cast<float>(std::max(0.0, colW)), static_cast<float>(std::max(0.0, ch)),
						static_cast<float>(static_cast<double>(row[i].bytes) / static_cast<double>(totalBytes)) });
					cy += ch;
				}
				rx += colW;
				rw = std::max(0.0, rw - colW);
			}
			else
			{
				const double rowH = std::min(rh, rowArea / rw);
				double cx = rx;
				for (std::size_t i = 0; i < row.size(); ++i)
				{
					const double cw = (i + 1 == row.size()) ? (rx + rw - cx) : (rowH > 0.0 ? row[i].area / rowH : 0.0);
					result.push_back({ row[i].node->id, row[i].node->key, row[i].node->category, row[i].bytes,
						static_cast<float>(cx), static_cast<float>(ry),
						static_cast<float>(std::max(0.0, cw)), static_cast<float>(std::max(0.0, rowH)),
						static_cast<float>(static_cast<double>(row[i].bytes) / static_cast<double>(totalBytes)) });
					cx += cw;
				}
				ry += rowH;
				rh = std::max(0.0, rh - rowH);
			}
			row.clear();
		};

		for (const auto& item : items)
		{
			const double shortSide = std::min(rw, rh);
			if (row.empty())
			{
				row.push_back(item);
				continue;
			}
			const double currentWorst = worstRatio(row, shortSide);
			row.push_back(item);
			const double newWorst = worstRatio(row, shortSide);
			if (newWorst > currentWorst)
			{
				row.pop_back();
				layoutRow();
				row.push_back(item);
			}
		}
		layoutRow();
		return result;
	}
}

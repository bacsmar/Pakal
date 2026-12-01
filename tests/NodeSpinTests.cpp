///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: NodeSpinTests.cpp
// Purpose: A static model's node turned (MeshComponent3D_Bgfx::spin_node: a vehicle's wheel that rolls),
//          without a GPU. The model is written here: a glTF whose root is turned a quarter about the
//          vertical, with a body and a wheel that share one material and have no pivot of their own
//          (the wheel's node sits at the model's origin, its triangles off it). The wheel turns about
//          the centre of its own box and about its axle as the node's frame has it; the submesh they
//          share draws in runs, the wheel's with its own matrix; a copy turns on its own.
///////////////////////////////////////////////////////////////////////////////////////////////////////
#include "bgfx/MeshComponent3D_Bgfx.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
	int g_failed = 0;
	void check(bool ok, const char* what)
	{
		std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
		if (!ok) ++g_failed;
	}

	std::string base64(const std::vector<uint8_t>& bytes)
	{
		static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		std::string out;
		for (size_t i = 0; i < bytes.size(); i += 3)
		{
			const uint32_t n = (uint32_t(bytes[i]) << 16) | (i + 1 < bytes.size() ? uint32_t(bytes[i + 1]) << 8 : 0u)
				| (i + 2 < bytes.size() ? uint32_t(bytes[i + 2]) : 0u);
			out += table[(n >> 18) & 63];
			out += table[(n >> 12) & 63];
			out += i + 1 < bytes.size() ? table[(n >> 6) & 63] : '=';
			out += i + 2 < bytes.size() ? table[n & 63] : '=';
		}
		return out;
	}

	template <typename T> void put(std::vector<uint8_t>& bytes, const std::vector<T>& values)
	{
		const size_t at = bytes.size();
		bytes.resize(at + values.size() * sizeof(T));
		std::memcpy(bytes.data() + at, values.data(), values.size() * sizeof(T));
		while (bytes.size() % 4) bytes.push_back(0);
	}

	// Bike (turned a quarter about +Y) -> Body (a triangle at the origin), Wheel (a square of 0.2 centred at (1, 0.5, 0)
	// in its node's frame, the node itself at the origin). One material.
	void write_bike(const std::string& path)
	{
		const std::vector<float> body = { 0, 0, 0, 0.2f, 0, 0, 0, 0.2f, 0 };
		const std::vector<float> wheel = { 0.9f, 0.4f, 0, 1.1f, 0.4f, 0, 1.1f, 0.6f, 0, 0.9f, 0.6f, 0 };
		const std::vector<uint16_t> bodyIndices = { 0, 1, 2 };
		const std::vector<uint16_t> wheelIndices = { 0, 1, 2, 0, 2, 3 };
		std::vector<uint8_t> bytes;
		put(bytes, body);          // 0, 36
		put(bytes, wheel);         // 36, 48
		put(bytes, bodyIndices);   // 84, 6 (+2)
		put(bytes, wheelIndices);  // 92, 12
		const float q = std::sqrt(0.5f);
		std::ofstream out(path);
		out << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
"nodes":[{"name":"Bike","rotation":[0,)" << q << ",0," << q << R"(],"children":[1,2]},{"name":"Body","mesh":0},{"name":"Wheel","mesh":1}],
"materials":[{"name":"paint"}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":2,"material":0}]},{"primitives":[{"attributes":{"POSITION":1},"indices":3,"material":0}]}],
"buffers":[{"byteLength":)" << bytes.size() << R"(,"uri":"data:application/octet-stream;base64,)" << base64(bytes) << R"("}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":48},{"buffer":0,"byteOffset":84,"byteLength":6},{"buffer":0,"byteOffset":92,"byteLength":12}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[0.2,0.2,0]},
{"bufferView":1,"componentType":5126,"count":4,"type":"VEC3","min":[0.9,0.4,0],"max":[1.1,0.6,0]},
{"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"},{"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"}]})";
	}

	// p through a column-major matrix
	void apply(const float m[16], const float p[3], float out[3])
	{
		for (int r = 0; r < 3; ++r) out[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r];
	}

	bool near(const float a[3], float x, float y, float z)
	{
		return std::fabs(a[0] - x) < 1e-4f && std::fabs(a[1] - y) < 1e-4f && std::fabs(a[2] - z) < 1e-4f;
	}
}

int main()
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);   // (each line out before a crash)
	const fs::path dir = fs::temp_directory_path() / "pakal_node_spin_tests";
	fs::remove_all(dir);
	fs::create_directories(dir);
	const std::string path = (dir / "bike.gltf").string();
	write_bike(path);

	auto bike = Pakal::MeshComponent3D_Bgfx::decode(path);
	check(bike != nullptr, "the bike decodes without a GPU");
	if (!bike)
	{
		std::printf("NodeSpinTests: FAILED\n");
		return 1;
	}

	const float axle[3] = { 1.0f, 0.0f, 0.0f };   // the wheel's axle, in its node's frame
	float m[16];
	check(bike->node_spin_matrix("Wheel", m) && m[0] == 1.0f && m[5] == 1.0f && m[10] == 1.0f && m[12] == 0.0f,
		"a node not turned is drawn as the file has it (identity)");
	std::vector<Pakal::MeshComponent3D_Bgfx::IndexRun> runs;
	bike->runs_of(0, runs);
	check(runs.empty(), "with nothing turned the submesh draws whole (no runs)");

	check(bike->spin_node("Wheel", axle, 1.5707963f), "the wheel turns");
	check(bike->node_spin_matrix("Wheel", m), "its matrix reads");
	// the root's quarter turn about +Y puts the node's (1, 0.5, 0) at (0, 0.5, -1) and its x axis along -z
	const float centre[3] = { 0.0f, 0.5f, -1.0f }, rim[3] = { 0.0f, 0.6f, -1.0f };
	float moved[3];
	apply(m, centre, moved);
	check(near(moved, 0.0f, 0.5f, -1.0f), "it turns about the centre of its own box, not the node's origin (no pivot needed)");
	apply(m, rim, moved);
	check(near(moved, 0.1f, 0.5f, -1.0f), "about its axle as the node's frame has it (the file's turn above it included)");

	bike->runs_of(0, runs);
	check(runs.size() == 2, "the shared submesh draws in two runs: the body's and the wheel's");
	if (runs.size() == 2)
	{
		check(runs[0].spin == -1 && runs[0].count == 3, "the body with the model's matrix");
		check(runs[1].spin == 0 && runs[1].count == 6 && runs[1].start == runs[0].start + 3, "the wheel with its own, right after");
	}

	check(!bike->spin_node("Bike", axle, 1.0f), "a node around a turned one does not turn (which turn would the wheel take?)");
	check(!bike->spin_node("Nothing", axle, 1.0f), "a name the model does not have does not turn");
	const float none[3] = { 0.0f, 0.0f, 0.0f };
	check(!bike->spin_node("Body", none, 1.0f), "nor about no axis");

	// a copy as the graphics system makes its instances (share_from; here over a second decoded model, no GPU needed)
	auto copy = Pakal::MeshComponent3D_Bgfx::decode(path);
	check(copy != nullptr, "a second one decodes");
	if (!copy) return 1;
	copy->share_from(*bike);
	copy->runs_of(0, runs);
	check(runs.empty(), "a copy shares the nodes, not the turn");
	check(copy->spin_node("Body", axle, 0.5f), "and turns its own");
	bike->runs_of(0, runs);
	check(runs.size() == 2 && runs[1].spin == 0, "the first's turn is still its own");

	check(bike->spin_node("Wheel", axle, 0.0f), "0 radians puts it back");
	bike->runs_of(0, runs);
	check(runs.empty() && bike->node_spin_matrix("Wheel", m) && m[12] == 0.0f && m[0] == 1.0f, "drawn whole again, as modelled");
	check(bike->spin_node("Bike", axle, 0.3f), "then the whole bike's node can turn");

	bike.reset();
	fs::remove_all(dir);
	std::printf("%s\n", g_failed ? "NodeSpinTests: FAILED" : "NodeSpinTests: all passed");
	return g_failed ? 1 : 0;
}

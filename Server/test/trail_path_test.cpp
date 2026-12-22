// Tower Defense's way-in markers (Sources/Client/TrailPath.h): they stay out of
// the ground and the walls, and none jumps when the viewer or the pack's leader
// takes a step.
#include <Client/TrailPath.h>

#include <cstdio>

using spades::MakeVector3;
using spades::Vector3;
namespace tp = spades::client::trailpath;

static int fails = 0;
static void Check(bool ok, const char* what) {
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

// z is down. A corridor one block wide along x, walls to its sides eight high, with a
// step of one up at x = 20, of two at x = 30, and down again at x = 40; then open
// ground from x = 50, where the way turns.
static int Top(int x, int y) {
	const int floor = x < 20 ? 50 : x < 30 ? 49 : x < 40 ? 47 : 50;
	return x < 50 && y != 10 ? floor - 8 : floor;
}
static bool Solid(int x, int y, int z) { return z >= Top(x, y); }

static float Deepest(const std::vector<Vector3>& path) {
	float worst = -100.0F;
	for (size_t i = 0; i + 1 < path.size(); i++)
		for (float f = 0.0F; f < 1.0F; f += 0.05F) {
			const Vector3 p = path[i] + (path[i + 1] - path[i]) * f;
			for (float u : {-0.2F, 0.2F})
				for (float v : {-0.2F, 0.2F})
					worst = std::max(worst, p.z + 0.2F - static_cast<float>(Top(
					  static_cast<int>(std::floor(p.x + u)), static_cast<int>(std::floor(p.y + v)))));
		}
	return worst;
}

int main() {
	auto way = [](float leader) {
		return std::vector<Vector3>{MakeVector3(leader, 10, leader < 20 ? 50.0F : 49.0F),
		                            MakeVector3(30, 10, 47), MakeVector3(40, 10, 50),
		                            MakeVector3(60, 10, 50), MakeVector3(60, 40, 50)};
	};
	for (float lateral : {-0.6F, -0.3F, 0.0F, 0.3F, 0.6F}) {
		const float d = Deepest(tp::Build(way(2), lateral, Solid));
		std::printf("lateral %.1f: lowest %.3f under the ground\n", lateral, d);
		Check(d <= 0.0F, "no marker in the ground or a wall");
	}

	const auto path = tp::Build(way(2), 0.3F, Solid);
	Check(std::fabs(path.front().x - 60.5F) < 0.7F && std::fabs(path.front().y - 40.5F) < 0.01F,
	      "the way is counted from the core");
	float farthest = 0.0F;
	for (size_t i = 0; i + 1 < path.size(); i++)
		farthest = std::max(farthest, (path[i + 1] - path[i]).GetLength());
	std::printf("longest gap between places %.2f\n", farthest);
	Check(farthest < 1.5F, "the places run on without a jump");

	// Every marker of one moment has one near it, as big, a moment later
	auto jump = [](const std::vector<tp::Dot>& a, const std::vector<tp::Dot>& b) {
		float worst = 0.0F;
		for (const auto& p : a) {
			float best = p.scale; // it may shrink away where it stands
			for (const auto& q : b)
				best = std::min(best, (p.position - q.position).GetLength() + std::fabs(p.scale - q.scale));
			worst = std::max(worst, best);
		}
		return worst;
	};
	std::vector<tp::Dot> before, after;
	float byViewer = 0.0F, byLeader = 0.0F, byTime = 0.0F;
	const auto longWay = tp::Build({MakeVector3(300, 60, 50), MakeVector3(60, 60, 50)}, 0.0F, Solid);
	for (float x = 60.0F; x < 200.0F; x += 0.1F) {
		tp::Place(longWay, 2.0F, 7.3, MakeVector3(x, 55, 47), 128.0F, 1280, before);
		tp::Place(longWay, 2.0F, 7.3, MakeVector3(x + 0.1F, 55, 47), 128.0F, 1280, after);
		// but for those the fog has already hidden
		std::vector<tp::Dot> seen;
		for (const auto& d : before)
			if ((d.position - MakeVector3(x, 55, 47)).GetLength() < 127.0F)
				seen.push_back(d);
		byViewer = std::max(byViewer, jump(seen, after));
	}
	for (float l = 2; l < 18; l += 1) {
		// the leader's own end does walk: look at the rest
		const Vector3 eye = MakeVector3(60, 30, 47);
		tp::Place(tp::Build(way(l), 0.3F, Solid), 2.0F, 7.3, eye, 128.0F, 1280, before);
		tp::Place(tp::Build(way(l + 1), 0.3F, Solid), 2.0F, 7.3, eye, 128.0F, 1280, after);
		std::vector<tp::Dot> rest;
		for (const auto& d : before)
			if (d.position.x > l + 5.0F)
				rest.push_back(d);
		byLeader = std::max(byLeader, jump(rest, after));
	}
	for (double t = 5.0; t < 9.0; t += 0.01) {
		tp::Place(path, 2.0F, t, MakeVector3(60, 30, 47), 128.0F, 1280, before);
		tp::Place(path, 2.0F, t + 0.01, MakeVector3(60, 30, 47), 128.0F, 1280, after);
		byTime = std::max(byTime, jump(before, after));
	}
	std::printf("largest jump: viewer's step %.3f, leader's step %.3f, 1/100 s %.3f\n", byViewer, byLeader, byTime);
	Check(byViewer < 0.06F, "the viewer's step moves no marker");
	Check(byLeader < 0.06F, "the leader's step moves no other marker");
	Check(byTime < 0.12F, "the markers walk smoothly");

	Check(tp::Build({}, 0.3F, Solid).empty(), "no way, no markers");
	tp::Place(tp::Build({MakeVector3(60, 60, 50)}, 0.3F, Solid), 2.0F, 1.5, MakeVector3(60, 60, 47),
	          128.0F, 10, before);
	Check(before.size() == 1, "a way of one block has one marker");
	tp::Place(path, 0.5F, 1.5, MakeVector3(60, 30, 47), 128.0F, 20, before);
	Check(before.size() == 20, "no more than allowed");
	return fails != 0;
}

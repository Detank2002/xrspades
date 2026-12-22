// The colour store of large maps (Sources/Client/SparseMapColors.h), against a
// plain array of every block's colour, through loading, edits and tidying up.

#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include <Client/SparseMapColors.h>

using spades::client::SparseMapColors;

namespace {
	constexpr int Size = 128;

	struct Reference {
		std::vector<std::uint32_t> colors = std::vector<std::uint32_t>(Size * Size * 64);
		std::vector<bool> set = std::vector<bool>(Size * Size * 64);
		static std::size_t Index(int x, int y, int z) {
			return ((std::size_t)x * Size + y) * 64 + z;
		}
	};

	bool Same(const SparseMapColors& store, const Reference& ref) {
		for (int x = 0; x < Size; x++)
			for (int y = 0; y < Size; y++)
				for (int z = 0; z < 64; z++) {
					const std::size_t i = Reference::Index(x, y, z);
					const std::uint32_t* color = store.Find(x, y, z);
					if ((color != nullptr) != ref.set[i] || (color && *color != ref.colors[i])) {
						std::printf("FAIL: block %d,%d,%d\n", x, y, z);
						return false;
					}
				}
		return true;
	}
} // namespace

int main() {
	std::mt19937 random(1234);
	SparseMapColors store(Size, Size);
	Reference ref;
	if (!Same(store, ref))
		return 1;

	for (int x = 0; x < Size; x++)
		for (int y = 0; y < Size; y++) {
			std::uint32_t colors[64];
			// Empty, full and in between
			const std::uint64_t mask = x == 0 ? 0 : x == 1 ? ~0ULL
			                         : ((std::uint64_t)random() << 32 | random()) &
			                             ((std::uint64_t)random() << 32 | random());
			for (int z = 0; z < 64; z++) {
				colors[z] = random();
				if ((mask >> z) & 1) {
					ref.set[Reference::Index(x, y, z)] = true;
					ref.colors[Reference::Index(x, y, z)] = colors[z];
				}
			}
			store.SetColumn(x, y, mask, colors);
		}
	for (int t = 0; t < 4; t++)
		store.ShrinkTile(t / 2, t % 2);
	if (!Same(store, ref))
		return 1;

	// Enough edits to fill columns, move them and tidy up several times
	for (int round = 0; round < 4; round++) {
		for (int i = 0; i < 300000; i++) {
			const int x = random() % Size, y = random() % Size, z = random() % 64;
			const std::uint32_t color = random();
			store.Set(x, y, z, color);
			ref.set[Reference::Index(x, y, z)] = true;
			ref.colors[Reference::Index(x, y, z)] = color;
		}
		if (!Same(store, ref))
			return 1;
	}
	// Tidied up: no more than about twice what the colours take
	const std::size_t dense = ref.colors.size() * sizeof(std::uint32_t);
	if (store.GetMemoryUsage() > dense * 5 / 2) {
		std::printf("FAIL: %zu bytes kept for %zu\n", store.GetMemoryUsage(), dense);
		return 1;
	}
	std::printf("sparse map colours: ok\n");
	return 0;
}

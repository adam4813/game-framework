#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine/save/file/file_save_store.hpp"
#include "temp_directory.hpp"

using engine::save::FileSaveStore;
using test_support::TempDirectory;

namespace {

#if defined(_WIN32)
constexpr const char* kTestExecutable = "save_slots_test.exe";
#else
constexpr const char* kTestExecutable = "save_slots_test";
#endif

// A headless engine world with the save module, whose saves are files in `saveDir`.
struct SaveWorld {
	engine::EngineContext ctx;

	explicit SaveWorld(const std::filesystem::path& saveDir) {
		auto& world = *ctx.GetWorld();
		engine::save::SetBackend(world, std::make_unique<FileSaveStore>(saveDir));
		world.import<engine::save::SaveModule>();
	}

	[[nodiscard]] const flecs::world& World() const { return *ctx.GetWorld(); }
};

TEST(SaveSlots, ASaveWrittenIsReadBack) {
	const TempDirectory dir{"save_slots_test_write"};
	const SaveWorld w{dir.Path()};

	engine::save::Write(w.World(), "world", R"({"day": 3})");

	EXPECT_TRUE(engine::save::Has(w.World(), "world"));
	EXPECT_EQ(engine::save::Read(w.World(), "world"), R"({"day": 3})");
	EXPECT_TRUE(std::filesystem::is_regular_file(dir.Path() / "world.json"));
}

TEST(SaveSlots, ASaveOutlivesTheWorldThatWroteIt) {
	const TempDirectory dir{"save_slots_test_restart"};
	engine::save::Write(SaveWorld{dir.Path()}.World(), "world", "v1");

	const SaveWorld restarted{dir.Path()};

	EXPECT_EQ(engine::save::Read(restarted.World(), "world"), "v1");
}

TEST(SaveSlots, AMissingSlotReadsAsEmpty) {
	const TempDirectory dir{"save_slots_test_missing"};
	const SaveWorld w{dir.Path()};

	EXPECT_FALSE(engine::save::Has(w.World(), "nothing"));
	EXPECT_EQ(engine::save::Read(w.World(), "nothing"), "");
	EXPECT_TRUE(engine::save::List(w.World()).empty());
}

TEST(SaveSlots, ADeletedSaveIsGone) {
	const TempDirectory dir{"save_slots_test_delete"};
	const SaveWorld w{dir.Path()};
	engine::save::Write(w.World(), "world", "v1");

	engine::save::Delete(w.World(), "world");

	EXPECT_FALSE(engine::save::Has(w.World(), "world"));
	EXPECT_EQ(engine::save::Read(w.World(), "world"), "");
}

TEST(SaveSlots, ListReturnsSlotNamesSorted) {
	const TempDirectory dir{"save_slots_test_list"};
	const SaveWorld w{dir.Path()};
	engine::save::Write(w.World(), "zeta", "1");
	engine::save::Write(w.World(), "alpha", "2");
	engine::save::Write(w.World(), "mid", "3");

	EXPECT_EQ(engine::save::List(w.World()), (std::vector<std::string>{"alpha", "mid", "zeta"}));
}

TEST(SaveSlots, AWriteSaysWhetherItSaved) {
	const TempDirectory dir{"save_slots_test_result"};
	const SaveWorld w{dir.Path()};
	EXPECT_TRUE(engine::save::Write(w.World(), "world", "v1"));

	// A slot that can't be replaced: a directory with something in it has its name.
	std::filesystem::create_directories(dir.Path() / "blocked.json" / "inside");
	EXPECT_FALSE(engine::save::Write(w.World(), "blocked", "v1"));
	EXPECT_EQ(engine::save::List(w.World()), std::vector<std::string>{"world"}) << "no half-written slot is left";
}

TEST(SaveSlots, AnInvalidSlotNameWritesNothing) {
	const TempDirectory dir{"save_slots_test_invalid"};
	const SaveWorld w{dir.Path()};

	EXPECT_FALSE(engine::save::Write(w.World(), "../escape", "x"));

	EXPECT_FALSE(engine::save::Has(w.World(), "../escape"));
	EXPECT_FALSE(std::filesystem::exists(dir.Path().parent_path() / "escape.json"));
}

TEST(SaveSlots, ThePreviousSaveSurvivesAnInterruptedWrite) {
	const TempDirectory dir{"save_slots_test_interrupted"};
	engine::save::Write(SaveWorld{dir.Path()}.World(), "world", "v1");
	// A crash mid-write leaves the temporary file half written beside the slot.
	dir.Write("world.json.tmp", "{\"da");

	const SaveWorld restarted{dir.Path()};

	EXPECT_EQ(engine::save::Read(restarted.World(), "world"), "v1");
	EXPECT_EQ(engine::save::List(restarted.World()), std::vector<std::string>{"world"});
}

TEST(SaveSlots, AWriteReplacesALeftoverTemporaryFile) {
	const TempDirectory dir{"save_slots_test_leftover"};
	const SaveWorld w{dir.Path()};
	engine::save::Write(w.World(), "world", "v1");
	dir.Write("world.json.tmp", "{\"da");

	engine::save::Write(w.World(), "world", "v2");

	EXPECT_EQ(engine::save::Read(w.World(), "world"), "v2");
	EXPECT_FALSE(std::filesystem::exists(dir.Path() / "world.json.tmp"));
}

TEST(SaveSlots, AHeadlessWorldWithNoSetupSavesNowhere) {
	engine::EngineContext ctx;
	auto& world = *ctx.GetWorld();
	world.import<engine::save::SaveModule>();

	EXPECT_FALSE(engine::save::Write(world, "world", "v1"));

	EXPECT_FALSE(engine::save::Has(world, "world"));
	EXPECT_EQ(engine::save::Read(world, "world"), "");
	EXPECT_TRUE(engine::save::List(world).empty());
}

TEST(SaveSlots, AWorldWithoutTheSaveModuleSavesNowhere) {
	engine::EngineContext ctx;
	auto& world = *ctx.GetWorld();

	EXPECT_FALSE(engine::save::Write(world, "world", "v1"));
	engine::save::Delete(world, "world");

	EXPECT_FALSE(engine::save::Has(world, "world"));
	EXPECT_EQ(engine::save::Read(world, "world"), "");
	EXPECT_TRUE(engine::save::List(world).empty());
}

TEST(SaveSlots, ABackendSetAfterImportReplacesTheNullOne) {
	const TempDirectory dir{"save_slots_test_late_backend"};
	engine::EngineContext ctx;
	auto& world = *ctx.GetWorld();
	world.import<engine::save::SaveModule>();

	engine::save::SetBackend(world, std::make_unique<FileSaveStore>(dir.Path()));
	engine::save::Write(world, "world", "v1");

	EXPECT_EQ(engine::save::Read(world, "world"), "v1");
}

TEST(SaveSlots, TheDesktopSaveDirectoryIsASavesFolderBesideTheExecutable) {
	const auto dir = engine::save::DefaultSaveDirectory();

	EXPECT_TRUE(dir.is_absolute());
	EXPECT_EQ(dir.filename(), "saves");
	EXPECT_TRUE(std::filesystem::is_regular_file(dir.parent_path() / kTestExecutable));
}

} // namespace

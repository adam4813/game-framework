// gfx's shader source loader: the prepended GLSL header, #include splicing, and the line map that names the file and
// line of each line of the spliced source (a WGSL compile error's file:line).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "engine/gfx/shaders/shader_source.hpp"

using engine::gfx::LoadShaderSource;
using engine::gfx::ShaderSource;

namespace {

constexpr auto kHeader = "#version 330\n";

// A directory of shader files, removed with the test.
class ShaderSourceTest : public testing::Test {
protected:
	void SetUp() override {
		dir = std::filesystem::temp_directory_path()
			  / (std::string("shader_source_") + testing::UnitTest::GetInstance()->current_test_info()->name());
		std::filesystem::create_directories(dir / "lib");
	}
	void TearDown() override { std::filesystem::remove_all(dir); }

	void Write(const std::string& name, const std::string& text) const {
		std::ofstream{dir / name, std::ios::binary} << text;
	}

	std::filesystem::path dir;
};

} // namespace

TEST_F(ShaderSourceTest, TheHeaderGoesFirst) {
	Write("a.fs", "void main() {}\n");
	EXPECT_EQ(LoadShaderSource(dir / "a.fs", kHeader), "#version 330\nvoid main() {}\n");
}

TEST_F(ShaderSourceTest, AShaderWithItsOwnVersionKeepsIt) {
	Write("a.fs", "#version 100\nvoid main() {}\n");
	EXPECT_EQ(LoadShaderSource(dir / "a.fs", kHeader), "#version 100\nvoid main() {}\n");
}

TEST_F(ShaderSourceTest, AnIncludeIsReplacedByTheFileNextToIt) {
	Write("lib/shared.glsl", "#include \"more.glsl\"\nfloat shared;\n");
	Write("lib/more.glsl", "float more;\n");
	Write("a.fs", "#include \"lib/shared.glsl\"\nvoid main() {}\n");
	EXPECT_EQ(LoadShaderSource(dir / "a.fs", kHeader), "#version 330\nfloat more;\nfloat shared;\nvoid main() {}\n");
}

TEST_F(ShaderSourceTest, AFileIsIncludedOnce) {
	Write("shared.glsl", "float shared;\n");
	Write("a.fs", "#include \"shared.glsl\"\n#include \"shared.glsl\"\n#include \"a.fs\"\nvoid main() {}\n");
	EXPECT_EQ(LoadShaderSource(dir / "a.fs", kHeader), "#version 330\nfloat shared;\nvoid main() {}\n");
}

TEST_F(ShaderSourceTest, WindowsLineEndingsAreDropped) {
	Write("a.fs", "float x;\r\nvoid main() {}\r\n");
	EXPECT_EQ(LoadShaderSource(dir / "a.fs", kHeader), "#version 330\nfloat x;\nvoid main() {}\n");
}

TEST_F(ShaderSourceTest, AMissingFileIsNamedInTheError) {
	Write("a.fs", "#include \"nowhere.glsl\"\n");
	const auto missing_include = LoadShaderSource(dir / "a.fs", kHeader);
	ASSERT_FALSE(missing_include);
	EXPECT_NE(missing_include.error().find("nowhere.glsl"), std::string::npos);

	const auto missing_shader = LoadShaderSource(dir / "b.fs", kHeader);
	ASSERT_FALSE(missing_shader);
	EXPECT_NE(missing_shader.error().find("b.fs"), std::string::npos);
}

TEST_F(ShaderSourceTest, EachLineIsLocatedInItsOwnFile) {
	Write("lib/shared.wgsl", "const a = 1;\nconst b = 2;\n");
	Write("a.wgsl", "// top\n#include \"lib/shared.wgsl\"\nconst c = 3;\n");
	ShaderSource source;
	ASSERT_TRUE(source.AppendFile(dir / "a.wgsl"));

	EXPECT_EQ(source.Text(), "// top\nconst a = 1;\nconst b = 2;\nconst c = 3;\n");
	const std::string a = (dir / "a.wgsl").generic_string();
	const std::string shared = (dir / "lib/shared.wgsl").generic_string();
	EXPECT_EQ(source.Locate(1), a + ":1");
	EXPECT_EQ(source.Locate(2), shared + ":1");
	EXPECT_EQ(source.Locate(3), shared + ":2");
	EXPECT_EQ(source.Locate(4), a + ":3");
}

TEST_F(ShaderSourceTest, GeneratedTextIsLocatedByItsName) {
	Write("a.wgsl", "const c = 3;\n");
	ShaderSource source;
	source.AppendText("const ALPHA_MASK = true;\nconst UNLIT = false;\n", "<variant>");
	ASSERT_TRUE(source.AppendFile(dir / "a.wgsl"));

	EXPECT_EQ(source.Text(), "const ALPHA_MASK = true;\nconst UNLIT = false;\nconst c = 3;\n");
	EXPECT_EQ(source.Locate(2), "<variant>:2");
	EXPECT_EQ(source.Locate(3), (dir / "a.wgsl").generic_string() + ":1");
}

TEST_F(ShaderSourceTest, AFileAppendedTwiceGoesInOnce) {
	Write("common.wgsl", "const k = 1;\n");
	Write("a.wgsl", "#include \"common.wgsl\"\nconst c = k;\n");
	ShaderSource source;
	ASSERT_TRUE(source.AppendFile(dir / "common.wgsl"));
	ASSERT_TRUE(source.AppendFile(dir / "a.wgsl"));

	EXPECT_EQ(source.Text(), "const k = 1;\nconst c = k;\n");
}

TEST_F(ShaderSourceTest, ALineOutsideTheSourceIsUnknown) {
	ShaderSource source;
	source.AppendText("const a = 1;\n", "<prelude>");

	EXPECT_EQ(source.Locate(0), "?");
	EXPECT_EQ(source.Locate(2), "?");
}

TEST_F(ShaderSourceTest, AppendingAMissingFileNamesIt) {
	ShaderSource source;
	const auto result = source.AppendFile(dir / "gone.wgsl");

	ASSERT_FALSE(result);
	EXPECT_NE(result.error().find("gone.wgsl"), std::string::npos);
}

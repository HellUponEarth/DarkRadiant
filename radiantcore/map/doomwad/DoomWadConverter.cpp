// Code Modification - Doom WAD Import: this whole file is new.
#include "idoomwad.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>

#include "i18n.h"
#include "icommandsystem.h"
#include "ifiletypes.h"
#include "igame.h"
#include "itextstream.h"

#include "command/ExecutionFailure.h"
#include "module/StaticModule.h"
#include "os/dir.h"
#include "os/file.h"
#include "os/fs.h"
#include "os/path.h"
#include "string/case_conv.h"

#include "GeometryConverter.h"
#include "WadFile.h"

namespace map
{

namespace wad
{

namespace
{
    constexpr const char* const MaterialText = R"(// Plain materials of maps converted from Doom WADs, meant to be replaced.
// One repetition of a texture is 128 units wide, the lines are 16 and 64 units apart.

textures/blockout/wall
{
	qer_editorimage	textures/blockout/wall.tga
	diffusemap	textures/blockout/wall.tga
}

textures/blockout/floor
{
	qer_editorimage	textures/blockout/floor.tga
	diffusemap	textures/blockout/floor.tga
}

textures/blockout/ceiling
{
	qer_editorimage	textures/blockout/ceiling.tga
	diffusemap	textures/blockout/ceiling.tga
}

// Ceilings that were open sky
textures/blockout/sky
{
	qer_editorimage	textures/blockout/sky.tga
	noShadows
	forceOpaque
	{
		map	textures/blockout/sky.tga
	}
}

// See-through walls. The ones that can be walked through in Doom are not solid.
textures/blockout/grate
{
	qer_editorimage	textures/blockout/grate.tga
	{
		blend		diffusemap
		map			textures/blockout/grate.tga
		alphaTest	0.5
	}
}

textures/blockout/grate_passable
{
	qer_editorimage	textures/blockout/grate.tga
	nonsolid
	{
		blend		diffusemap
		map			textures/blockout/grate.tga
		alphaTest	0.5
	}
}

// Even light without shadows, to look at a map that has no lights yet
lights/blockout_preview
{
	ambientLight
	lightFalloffImage	textures/blockout/white.tga
	{
		forceHighQuality
		map	textures/blockout/white.tga
		colored
		zeroClamp
	}
}
)";

    struct Colour
    {
        int r, g, b;
        int a = 255;
    };

    void writeFile(const std::string& path, const std::string& data)
    {
        std::ofstream stream(fs::path(path), std::ios::binary | std::ios::trunc);
        stream.write(data.data(), static_cast<std::streamsize>(data.size()));
        stream.close();

        if (!stream)
        {
            throw WadError("Cannot write the file " + path);
        }
    }

    // Square 32 bit TGA image
    std::string createImage(int size, const std::function<Colour(int, int)>& getPixel)
    {
        std::string data(18, '\0');
        data[2] = 2; // uncompressed RGB
        data[12] = data[14] = static_cast<char>(size & 0xff);
        data[13] = data[15] = static_cast<char>(size >> 8);
        data[16] = 32;
        data[17] = 8; // bits of the alpha channel

        for (int y = 0; y < size; ++y)
        {
            for (int x = 0; x < size; ++x)
            {
                auto colour = getPixel(x, y);
                data += static_cast<char>(colour.b);
                data += static_cast<char>(colour.g);
                data += static_cast<char>(colour.r);
                data += static_cast<char>(colour.a);
            }
        }

        return data;
    }

    std::string createGrate()
    {
        // Bars with a width of 4 units and a distance of 16 units
        return createImage(256, [](int x, int y)
        {
            auto isBar = (x + 4) % 32 < 8 || (y + 4) % 128 < 8;
            return isBar ? Colour{ 150, 130, 100, 255 } : Colour{ 150, 130, 100, 0 };
        });
    }

    std::string createGrid(const Colour& base)
    {
        constexpr int Size = 256; // two pixels per unit

        return createImage(Size, [&](int x, int y)
        {
            auto isLine = [&](int spacing, int width)
            {
                auto half = width / 2;
                return (x + half) % spacing < width || (y + half) % spacing < width;
            };

            auto factor = isLine(128, 4) ? 1.5 : isLine(32, 2) ? 1.2 : 1.0;

            return Colour
            {
                std::min(255, static_cast<int>(base.r * factor)),
                std::min(255, static_cast<int>(base.g * factor)),
                std::min(255, static_cast<int>(base.b * factor))
            };
        });
    }
}

class DoomWadConverter :
    public IDoomWadConverter
{
public:
    std::string getName() const override
    {
        static std::string _name(MODULE_DOOMWADCONVERTER);
        return _name;
    }

    StringSet getDependencies() const override
    {
        static StringSet _dependencies{ MODULE_COMMANDSYSTEM, MODULE_FILETYPES, MODULE_GAMEMANAGER };
        return _dependencies;
    }

    void initialiseModule(const IApplicationContext&) override
    {
        GlobalFiletypes().registerPattern(filetype::TYPE_DOOM_WAD, FileTypePattern(_("Doom WAD"), "wad", "*.wad"));

        // ConvertDoomWadMap <wadPath> <mapName> [<outputPath>] [<scale>]
        GlobalCommandSystem().addCommand("ConvertDoomWadMap",
            std::bind(&DoomWadConverter::convertCmd, this, std::placeholders::_1),
            { cmd::ARGTYPE_STRING, cmd::ARGTYPE_STRING, cmd::ARGTYPE_STRING | cmd::ARGTYPE_OPTIONAL,
              cmd::ARGTYPE_DOUBLE | cmd::ARGTYPE_OPTIONAL });
    }

    std::vector<std::string> getMapNames(const std::string& wadPath) override
    {
        return WadFile(wadPath).getMapNames();
    }

    ConversionResult convert(const ConversionSettings& settings) override
    {
        return convertGeometry(WadFile(settings.wadPath).loadMap(string::to_upper_copy(settings.mapName)), settings);
    }

    std::string getDefaultMapPath(const std::string& mapName) override
    {
        auto fileName = string::to_lower_copy(mapName);

        // Map names come from the WAD, don't let them point to another folder
        for (auto& c : fileName)
        {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') c = '_';
        }

        return os::standardPathWithSlash(GlobalGameManager().getMapPath()) + "doom/" + fileName + ".map";
    }

    ConversionResult convertToFile(const ConversionSettings& settings, const std::string& mapPath) override
    {
        auto result = convert(settings);

        auto folder = fs::path(mapPath).parent_path();
        if (!folder.empty()) os::makeDirectory(folder.string());

        writeFile(mapPath, result.mapText);
        installMaterials();

        rMessage() << "Converted " << settings.mapName << " to " << mapPath << ": " << result.numBrushes
            << " brushes, " << result.numOpenedDoors << " doors opened, " << result.numSteps << " steps and "
            << result.numGrates << " grates added" << std::endl;

        return result;
    }

private:
    void convertCmd(const cmd::ArgumentList& args)
    {
        if (args.size() < 2)
        {
            rWarning() << "Usage: ConvertDoomWadMap <wadPath> <mapName> [<outputPath>] [<scale>]" << std::endl;
            return;
        }

        ConversionSettings settings;
        settings.wadPath = args[0].getString();
        settings.mapName = args[1].getString();
        if (args.size() > 3) settings.scale = args[3].getDouble();

        auto path = args.size() > 2 ? args[2].getString() : std::string();

        try
        {
            convertToFile(settings, path.empty() ? getDefaultMapPath(settings.mapName) : path);
        }
        catch (const std::runtime_error& ex)
        {
            throw cmd::ExecutionFailure(ex.what());
        }
    }

    // The maps folder is always in the folder of the active mod (or the base game if there's none)
    void installMaterials()
    {
        auto root = os::standardPathWithSlash(
            fs::path(os::standardPath(GlobalGameManager().getMapPath() + "/..")).lexically_normal().string());

        auto install = [&](const std::string& relativePath, const std::function<std::string()>& createData)
        {
            // Files from earlier conversions may have been changed by the user
            if (os::fileOrDirExists(root + relativePath)) return;
            writeFile(root + relativePath, createData());
        };

        os::makeDirectory(root + "materials");
        os::makeDirectory(root + "textures/blockout");

        install("materials/blockout.mtr", []() { return std::string(MaterialText); });
        install("textures/blockout/wall.tga", []() { return createGrid({ 120, 120, 120 }); });
        install("textures/blockout/floor.tga", []() { return createGrid({ 92, 104, 92 }); });
        install("textures/blockout/ceiling.tga", []() { return createGrid({ 96, 96, 112 }); });
        install("textures/blockout/sky.tga", []() { return createGrid({ 70, 110, 160 }); });
        install("textures/blockout/grate.tga", []() { return createGrate(); });
        install("textures/blockout/white.tga", []()
        {
            return createImage(16, [](int, int) { return Colour{ 255, 255, 255 }; });
        });
    }
};

module::StaticModuleRegistration<DoomWadConverter> doomWadConverterModule;

} // namespace

} // namespace
// End of Code Modification - Doom WAD Import

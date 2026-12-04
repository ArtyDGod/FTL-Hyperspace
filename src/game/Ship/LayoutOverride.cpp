// Hangar layouts: a design saved as hangar_<ship>.txt replaces that ship's room/door layout.
// <ship> is the blueprint name, for example PLAYER_SHIP_HARD. Without the file, nothing changes.
#include "Global.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

// Shared with LayoutReload.cpp
std::map<std::string, std::string> hangarLayoutOwners; // layout path -> player ship that has a design for it
int hangarBuildingShip = -1;          // which ship is being built: 0 player, 1 enemy, -1 none
std::string hangarBuildingBlueprint;  // and from which blueprint

HOOK_METHOD(Ship, OnInit, (ShipBlueprint* bp) -> void)
{
    LOG_HOOK("HOOK_METHOD -> Ship::OnInit -> Begin (LayoutOverride.cpp)\n")
    int previousShip = hangarBuildingShip;
    std::string previousBlueprint = hangarBuildingBlueprint;
    hangarBuildingShip = iShipId;
    hangarBuildingBlueprint = bp->blueprintName;
    super(bp);
    hangarBuildingShip = previousShip;
    hangarBuildingBlueprint = previousBlueprint;
}

HOOK_METHOD(ResourceControl, LoadFile, (const std::string& fileName) -> char*)
{
    LOG_HOOK("HOOK_METHOD -> ResourceControl::LoadFile -> Begin (LayoutOverride.cpp)\n")

    bool isLayout = fileName.size() > 9 && fileName.compare(0, 5, "data/") == 0 &&
                    fileName.compare(fileName.size() - 4, 4, ".txt") == 0;
    if (isLayout && hangarBuildingShip != 1) // enemy ships always keep their own layout
    {
        std::string ship;
        if (hangarBuildingShip == 0) ship = hangarBuildingBlueprint;
        else
        {
            auto owner = hangarLayoutOwners.find(fileName);
            if (owner != hangarLayoutOwners.end()) ship = owner->second;
        }

        if (!ship.empty())
        {
            std::ifstream file(("hangar_" + ship + ".txt").c_str(), std::ios::binary);
            if (file)
            {
                std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                if (!text.empty())
                {
                    // The caller owns this buffer, same as the one the game normally returns
                    char* buffer = new char[text.size() + 1];
                    std::memcpy(buffer, text.c_str(), text.size() + 1);
                    hs_log_file("LayoutOverride: loaded the hangar design for %s\n", ship.c_str());
                    return buffer;
                }
            }
        }
    }

    return super(fileName);
}

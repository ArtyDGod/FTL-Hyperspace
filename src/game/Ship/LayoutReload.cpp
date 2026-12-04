// Hangar editor for the player's ship, whichever ship that is.
// Opens from the hangar event (needs hangar.ftl) or with F7 outside combat.
// Move, add and delete rooms, edit doors, and swap systems between rooms of the same shape.
// The design is saved next to FTLGame.exe as hangar_<ship>.txt and hangar_<ship>_systems.txt.
#include "Global.h"
#include "CustomAugments.h"
#include "CustomShipSelect.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

extern std::unordered_map<std::string, int> playerVariables; // Hyperspace event variables

// From LayoutOverride.cpp
extern std::map<std::string, std::string> hangarLayoutOwners;
extern int hangarBuildingShip;
extern std::string hangarBuildingBlueprint;

// BEGIN LAYOUT MODEL (plain C++, no game code)
struct LRoom { int key, x, y, w, h; };   // key = room number in the loaded ship; new rooms get new keys
struct LDoor { int x, y, vertical; };    // which rooms it joins is worked out from its position

struct Layout
{
    std::vector<std::string> header;     // X_OFFSET, ELLIPSE and so on, kept as they are
    std::vector<LRoom> rooms;
    std::vector<LDoor> doors;
    std::map<int, std::vector<int>> systems; // system id -> room keys
    int nextKey = 0;
    std::map<int, std::pair<int, int>> shapes; // room size each system needs
    std::set<int> lower;                       // systems in the right or bottom half of a shared 2x2 room

    bool Parse(const std::string& text)
    {
        std::istringstream in(text);
        std::string word;
        header.clear(); rooms.clear(); doors.clear(); nextKey = 0;
        while (in >> word)
        {
            if (word == "ROOM")
            {
                LRoom r;
                if (!(in >> r.key >> r.x >> r.y >> r.w >> r.h)) return false;
                rooms.push_back(r);
                if (r.key >= nextKey) nextKey = r.key + 1;
            }
            else if (word == "DOOR")
            {
                LDoor d; int a, b;
                if (!(in >> d.x >> d.y >> a >> b >> d.vertical)) return false;
                doors.push_back(d);
            }
            else header.push_back(word);
        }
        return !rooms.empty();
    }

    LRoom* Find(int key)
    {
        for (LRoom& r : rooms) if (r.key == key) return &r;
        return nullptr;
    }

    int RoomAt(int x, int y) const
    {
        for (const LRoom& r : rooms)
        {
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return r.key;
        }
        return -1;
    }

    // The rooms on both sides of a wall: right/left for vertical walls, upper/lower for horizontal
    void Sides(const LDoor& d, int& a, int& b) const
    {
        a = d.vertical ? RoomAt(d.x, d.y) : RoomAt(d.x, d.y - 1);
        b = d.vertical ? RoomAt(d.x - 1, d.y) : RoomAt(d.x, d.y);
    }

    bool CanPlace(int ignoreKey, int x, int y, int w, int h, int cols, int rows) const
    {
        if (x < 0 || y < 0 || x + w > cols || y + h > rows) return false;
        for (const LRoom& r : rooms)
        {
            if (r.key == ignoreKey) continue;
            if (x < r.x + r.w && r.x < x + w && y < r.y + r.h && r.y < y + h) return false;
        }
        return true;
    }

    // Drop doors that no longer sit on a wall
    void CleanDoors()
    {
        for (size_t i = doors.size(); i-- > 0;)
        {
            int a, b;
            Sides(doors[i], a, b);
            if (a == b) doors.erase(doors.begin() + i);
        }
    }

    bool Move(int key, int x, int y, int cols, int rows)
    {
        LRoom* room = Find(key);
        if (!room || !CanPlace(key, x, y, room->w, room->h, cols, rows)) return false;
        if (room->x == x && room->y == y) return true;
        int dx = x - room->x, dy = y - room->y;
        std::vector<LDoor> kept, airlocks;
        for (const LDoor& d : doors)
        {
            int a, b;
            Sides(d, a, b);
            if (a != key && b != key) kept.push_back(d);
            else if (a == -1 || b == -1) airlocks.push_back({d.x + dx, d.y + dy, d.vertical});
            // doors to a neighbour are dropped
        }
        room->x = x;
        room->y = y;
        for (const LDoor& d : airlocks)
        {
            bool taken = false;
            for (const LDoor& k : kept) taken = taken || (k.x == d.x && k.y == d.y && k.vertical == d.vertical);
            if (!taken) kept.push_back(d);
        }
        doors = kept;
        CleanDoors();
        return true;
    }

    bool Add(int x, int y, int w, int h, int cols, int rows)
    {
        if (rooms.size() >= 99 || !CanPlace(-1, x, y, w, h, cols, rows)) return false;
        rooms.push_back({nextKey++, x, y, w, h});
        CleanDoors();
        return true;
    }

    bool HasSystem(int key) const
    {
        for (const auto& s : systems)
        {
            for (int room : s.second) if (room == key) return true;
        }
        return false;
    }

    bool Delete(int key)
    {
        if (rooms.size() <= 1 || !Find(key) || HasSystem(key)) return false;
        for (size_t i = doors.size(); i-- > 0;)
        {
            int a, b;
            Sides(doors[i], a, b);
            if (a == key || b == key) doors.erase(doors.begin() + i);
        }
        for (size_t i = 0; i < rooms.size(); ++i)
        {
            if (rooms[i].key == key) { rooms.erase(rooms.begin() + i); break; }
        }
        return true;
    }

    bool ToggleDoor(int x, int y, int vertical)
    {
        for (size_t i = 0; i < doors.size(); ++i)
        {
            if (doors[i].x == x && doors[i].y == y && doors[i].vertical == vertical)
            {
                doors.erase(doors.begin() + i);
                return true;
            }
        }
        LDoor d = {x, y, vertical};
        int a, b;
        Sides(d, a, b);
        if (a == b) return false;
        doors.push_back(d);
        return true;
    }

    // Same shape, either way round (2x1 and 1x2, 3x2 and 2x3, and so on)
    static bool Fits(int w, int h, int needW, int needH)
    {
        return (w == needW && h == needH) || (w == needH && h == needW);
    }

    // Does this system only need two squares?
    bool Small(int id) const
    {
        auto s = shapes.find(id);
        return s != shapes.end() && s->second.first * s->second.second == 2;
    }

    std::vector<int> Occupants(int key) const
    {
        std::vector<int> result;
        for (const auto& s : systems)
        {
            for (int room : s.second) if (room == key) { result.push_back(s.first); break; }
        }
        return result;
    }

    // A 2x2 room used by two-square systems, which take half of it each
    bool Shared(int key) const
    {
        const LRoom* r = Lookup(key);
        if (!r || r->w != 2 || r->h != 2) return false;
        std::vector<int> ids = Occupants(key);
        for (int id : ids) if (!Small(id)) return false;
        return !ids.empty();
    }

    // Halves are left and right only when every system in them came in a 1x2 room, otherwise top and bottom
    bool SideBySide(int key, int extra = -1) const
    {
        std::vector<int> ids = Occupants(key);
        if (extra != -1) ids.push_back(extra);
        for (int id : ids)
        {
            auto s = shapes.find(id);
            if (s == shapes.end() || s->second.first != 1) return false;
        }
        return !ids.empty();
    }

    // The system in a room; half only matters when the room is shared. -1 if none.
    int SystemAt(int key, int half) const
    {
        std::vector<int> ids = Occupants(key);
        if (ids.empty()) return -1;
        if (!Shared(key)) return ids[0];
        for (int id : ids) if ((int)lower.count(id) == half) return id;
        return -1;
    }

    // Is there space for this system in the room?
    bool CanHold(int key, int id) const
    {
        const LRoom* r = Lookup(key);
        if (!r) return false;
        std::vector<int> others;
        for (int other : Occupants(key)) if (other != id) others.push_back(other);
        if (Small(id) && r->w == 2 && r->h == 2)
        {
            for (int other : others) if (!Small(other)) return false;
            return others.size() < 2;
        }
        if (!others.empty()) return false;
        auto s = shapes.find(id);
        return s == shapes.end() || Fits(r->w, r->h, s->second.first, s->second.second);
    }

    void TakeSystem(int id, int from)
    {
        auto it = systems.find(id);
        if (it == systems.end()) return;
        for (size_t i = it->second.size(); i-- > 0;) if (it->second[i] == from) it->second.erase(it->second.begin() + i);
        if (it->second.empty()) { systems.erase(it); lower.erase(id); }
    }

    // Put a system in a room that can hold it. from is the room it leaves, or -1 for a new one.
    void PutSystem(int id, int from, int to, int half)
    {
        const LRoom* r = Lookup(to);
        if (!r || r->w != 2 || r->h != 2 || !Small(id)) half = 0; // only shared rooms have halves
        else for (int other : Occupants(to)) if (other != id) half = lower.count(other) ? 0 : 1; // the free half
        std::vector<int>& rooms = systems[id];
        bool placed = false;
        for (int& room : rooms) if (room == from) { room = to; placed = true; }
        if (!placed) rooms.push_back(to);
        if (half) lower.insert(id);
        else lower.erase(id);
    }

    // Move a system to a room (and half), swapping with whatever is there if there is no space
    bool MoveSystem(int id, int from, int to, int half)
    {
        if (id == 6 || to == PilotRoom() || !Lookup(to)) return false; // piloting stays put
        if (from == to)
        {
            if (!Shared(to) || (int)lower.count(id) == half) return true;
            for (int other : Occupants(to))
            {
                if (lower.count(other)) lower.erase(other);
                else lower.insert(other);
            }
            return true;
        }
        if (CanHold(to, id)) { PutSystem(id, from, to, half); return true; }

        int other = SystemAt(to, half);
        if (other == -1 || other == id || other == 6 || from == -1) return false;
        int mine = lower.count(id) ? 1 : 0, theirs = lower.count(other) ? 1 : 0;
        Layout next = *this;
        next.TakeSystem(id, from);
        next.TakeSystem(other, to);
        if (!next.CanHold(to, id)) return false;
        next.PutSystem(id, -1, to, theirs);
        if (!next.CanHold(from, other)) return false;
        next.PutSystem(other, -1, from, mine);
        *this = next;
        return true;
    }

    // The layout the game gets: it allows one system per room, so every shared room
    // becomes two two-square rooms joined by two doors
    Layout Expand(std::vector<std::pair<int, int>>& halves) const
    {
        Layout out = *this;
        halves.clear();
        for (const LRoom& r : rooms)
        {
            if (!Shared(r.key)) continue;
            bool side = SideBySide(r.key);
            int other = out.nextKey++;
            LRoom* first = out.Find(r.key);
            first->w = side ? 1 : 2;
            first->h = side ? 2 : 1;
            out.rooms.push_back({other, r.x + (side ? 1 : 0), r.y + (side ? 0 : 1), side ? 1 : 2, side ? 2 : 1});
            for (int i = 0; i < 2; ++i)
            {
                if (side) out.doors.push_back({r.x + 1, r.y + i, 1});
                else out.doors.push_back({r.x + i, r.y + 1, 0});
            }
            for (auto& s : out.systems)
            {
                if (!lower.count(s.first)) continue;
                for (int& room : s.second) if (room == r.key) room = other;
            }
            halves.push_back(std::make_pair(r.key, other));
        }
        return out;
    }

    // Undo Expand for one pair of halves
    bool Merge(int a, int b)
    {
        const LRoom* ra = Lookup(a);
        const LRoom* rb = Lookup(b);
        if (!ra || !rb || a == b || ra->w * ra->h != 2 || rb->w != ra->w || rb->h != ra->h) return false;
        int x = ra->x < rb->x ? ra->x : rb->x, y = ra->y < rb->y ? ra->y : rb->y;
        bool side = ra->w == 1 && ra->y == rb->y && std::abs(ra->x - rb->x) == 1;
        bool stacked = ra->w == 2 && ra->x == rb->x && std::abs(ra->y - rb->y) == 1;
        if (!side && !stacked) return false;
        bool aIsLower = ra->x + ra->y > rb->x + rb->y;
        for (size_t i = doors.size(); i-- > 0;)
        {
            int p, q;
            Sides(doors[i], p, q);
            if ((p == a && q == b) || (p == b && q == a)) doors.erase(doors.begin() + i);
        }
        for (auto& s : systems)
        {
            for (int& room : s.second)
            {
                if (room != a && room != b) continue;
                if ((room == a) == aIsLower) lower.insert(s.first);
                else lower.erase(s.first);
                room = a;
            }
        }
        for (size_t i = 0; i < rooms.size(); ++i)
        {
            if (rooms[i].key == b) { rooms.erase(rooms.begin() + i); break; }
        }
        LRoom* merged = Find(a);
        merged->x = x;
        merged->y = y;
        merged->w = 2;
        merged->h = 2;
        return true;
    }

    // Key of the room with exactly this position and size
    int Matching(const LRoom& r) const
    {
        for (const LRoom& o : rooms) if (o.x == r.x && o.y == r.y && o.w == r.w && o.h == r.h) return o.key;
        return -1;
    }

    // The room holding piloting (system 6)
    int PilotRoom() const
    {
        auto it = systems.find(6);
        return it == systems.end() || it->second.empty() ? -1 : it->second[0];
    }

    bool InBounds(int cols, int rows) const
    {
        for (const LRoom& r : rooms)
        {
            if (r.x < 0 || r.y < 0 || r.x + r.w > cols || r.y + r.h > rows) return false;
        }
        return true;
    }

    const LRoom* Lookup(int key) const
    {
        for (const LRoom& r : rooms) if (r.key == key) return &r;
        return nullptr;
    }

    // Rooms must end before the pilot room starts. Some ships don't start that way,
    // so rooms that were already there are allowed while neither they nor the pilot move.
    bool PilotRightmost(const Layout& before) const
    {
        int pilot = PilotRoom();
        const LRoom* p = Lookup(pilot);
        if (!p) return true;
        const LRoom* oldPilot = before.Lookup(pilot);
        bool pilotStill = oldPilot && oldPilot->x == p->x && oldPilot->y == p->y;
        for (const LRoom& r : rooms)
        {
            if (r.key == pilot || r.x + r.w <= p->x) continue;
            const LRoom* old = before.Lookup(r.key);
            if (!pilotStill || !old || old->x != r.x || old->y != r.y) return false;
        }
        return true;
    }

    void Shift(int dx, int dy)
    {
        for (LRoom& r : rooms) { r.x += dx; r.y += dy; }
        for (LDoor& d : doors) { d.x += dx; d.y += dy; }
    }

    void Bounds(int& left, int& top, int& right, int& bottom) const
    {
        left = top = 1000;
        right = bottom = -1000;
        for (const LRoom& r : rooms)
        {
            if (r.x < left) left = r.x;
            if (r.y < top) top = r.y;
            if (r.x + r.w > right) right = r.x + r.w;
            if (r.y + r.h > bottom) bottom = r.y + r.h;
        }
    }

    // Change X_OFFSET or Y_OFFSET, without making a normal offset negative
    void AddOffset(const std::string& name, int delta)
    {
        for (size_t i = 0; i + 1 < header.size(); ++i)
        {
            if (header[i] != name) continue;
            int old = std::atoi(header[i + 1].c_str());
            int value = old + delta;
            if (value < 0 && old >= 0) value = 0;
            std::ostringstream out;
            out << value;
            header[i + 1] = out.str();
        }
    }

    // Turn hangar coordinates back into file coordinates. openX/openY is what was
    // added when the hangar opened. Rooms can't be negative, so the offset takes it up.
    Layout ForSaving(int openX, int openY) const
    {
        Layout out = *this;
        int left, top, right, bottom;
        Bounds(left, top, right, bottom);
        int extraX = openX - left > 0 ? openX - left : 0;
        int extraY = openY - top > 0 ? openY - top : 0;
        out.Shift(extraX - openX, extraY - openY);
        out.AddOffset("X_OFFSET", -extraX);
        out.AddOffset("Y_OFFSET", -extraY);
        return out;
    }

    // Rooms cost 5 per square, and selling one gives the same back
    static int RoomPrice(int squares) { return 5 * squares; }

    int RoomValue() const
    {
        int total = 0;
        for (const LRoom& r : rooms) total += RoomPrice(r.w * r.h);
        return total;
    }

    // Price of turning the ship as it is now (before) into this design. Negative means scrap back.
    int Cost(const Layout& before) const
    {
        std::map<int, const LRoom*> old;
        for (const LRoom& r : before.rooms) old[r.key] = &r;

        int total = 0;
        for (const LRoom& r : rooms)
        {
            auto it = old.find(r.key);
            if (it == old.end()) total += RoomPrice(r.w * r.h);                // new room
            else if (it->second->x != r.x || it->second->y != r.y) total += 15; // moved room
        }
        for (const LRoom& r : before.rooms)
        {
            if (!Lookup(r.key)) total -= RoomPrice(r.w * r.h);                 // sold room
        }
        for (const auto& s : systems)
        {
            auto it = before.systems.find(s.first);
            if (it == before.systems.end()) continue;
            std::set<int> then(it->second.begin(), it->second.end());
            for (int room : s.second) if (!then.count(room)) total += 15;      // moved system
        }

        for (const LDoor& d : doors)
        {
            bool existed = false;
            for (const LDoor& o : before.doors) existed = existed || (o.x == d.x && o.y == d.y && o.vertical == d.vertical);
            if (existed) continue;

            // An airlock that travelled with its room is free
            int a, b;
            Sides(d, a, b);
            bool carried = false;
            if (a == -1 || b == -1)
            {
                int key = a == -1 ? b : a;
                auto it = old.find(key);
                for (const LRoom& r : rooms)
                {
                    if (r.key != key || it == old.end()) continue;
                    int x = d.x - (r.x - it->second->x), y = d.y - (r.y - it->second->y);
                    for (const LDoor& o : before.doors)
                    {
                        if (o.x != x || o.y != y || o.vertical != d.vertical) continue;
                        int c, e;
                        before.Sides(o, c, e);
                        carried = carried || (c == key && e == -1) || (e == key && c == -1);
                    }
                }
            }
            if (!carried) total += 5;
        }
        return total;
    }

    // One hull per square; engine and piloting rooms give three per square
    int MaxHull() const
    {
        int engines = systems.count(1) && !systems.at(1).empty() ? systems.at(1)[0] : -1;
        int total = 0;
        for (const LRoom& r : rooms) total += r.w * r.h * (r.key == engines || r.key == PilotRoom() ? 3 : 1);
        return total;
    }

    // Evasion lost per room, by size: 2x2 is 5, two squares is 3
    static int RoomDrag(int squares) { return squares == 2 ? 3 : squares == 1 ? 2 : squares + 1; }

    int Drag() const
    {
        int total = 0;
        for (const LRoom& r : rooms) total += RoomDrag(r.w * r.h);
        return total;
    }

    int Airlocks() const
    {
        int total = 0;
        for (const LDoor& d : doors)
        {
            int a, b;
            Sides(d, a, b);
            if ((a == -1) != (b == -1)) ++total;
        }
        return total;
    }

    // Does this room share a stretch of wall with another room?
    bool Touches(int key) const
    {
        const LRoom* a = Lookup(key);
        if (!a) return false;
        for (const LRoom& b : rooms)
        {
            if (b.key == key) continue;
            bool sideBySide = (a->x + a->w == b.x || b.x + b.w == a->x) && a->y < b.y + b.h && b.y < a->y + a->h;
            bool stacked = (a->y + a->h == b.y || b.y + b.h == a->y) && a->x < b.x + b.w && b.x < a->x + a->w;
            if (sideBySide || stacked) return true;
        }
        return false;
    }

    bool RoomHasDoor(int key) const
    {
        for (const LDoor& d : doors)
        {
            int a, b;
            Sides(d, a, b);
            if (a == key || b == key) return true;
        }
        return false;
    }

    bool Connected() const
    {
        if (rooms.empty()) return false;
        std::set<int> seen = {rooms[0].key};
        bool grew = true;
        while (grew)
        {
            grew = false;
            for (const LDoor& d : doors)
            {
                int a, b;
                Sides(d, a, b);
                if (a == -1 || b == -1) continue;
                if (seen.count(a) != seen.count(b))
                {
                    seen.insert(a);
                    seen.insert(b);
                    grew = true;
                }
            }
        }
        return seen.size() == rooms.size();
    }

    // The game needs rooms numbered 0, 1, 2... Keep old numbers where possible.
    std::map<int, int> Numbering() const
    {
        std::map<int, int> ids;
        int count = rooms.size();
        std::vector<bool> used(count, false);
        for (const LRoom& r : rooms)
        {
            if (r.key < count) { ids[r.key] = r.key; used[r.key] = true; }
        }
        int next = 0;
        for (const LRoom& r : rooms)
        {
            if (r.key < count) continue;
            while (used[next]) ++next;
            ids[r.key] = next;
            used[next] = true;
        }
        return ids;
    }

    std::string LayoutText() const
    {
        std::map<int, int> ids = Numbering();
        std::map<int, const LRoom*> ordered;
        for (const LRoom& r : rooms) ordered[ids[r.key]] = &r;

        std::ostringstream out;
        for (const std::string& word : header) out << word << "\r\n";
        for (const auto& entry : ordered)
        {
            const LRoom& r = *entry.second;
            out << "ROOM\r\n" << entry.first << "\r\n" << r.x << "\r\n" << r.y << "\r\n" << r.w << "\r\n" << r.h << "\r\n";
        }
        for (const LDoor& d : doors)
        {
            int a, b;
            Sides(d, a, b);
            if (a == b) continue;
            if (a == -1) { a = b; b = -1; } // airlocks list the room first
            int idA = ids[a];
            int idB = b == -1 ? -1 : ids[b];
            out << "DOOR\r\n" << d.x << "\r\n" << d.y << "\r\n" << idA << "\r\n" << idB << "\r\n" << d.vertical << "\r\n";
        }
        return out.str();
    }

    std::string SystemsText(const std::vector<std::pair<int, int>>& halves = std::vector<std::pair<int, int>>(),
                            const std::string& signature = "") const
    {
        std::map<int, int> ids = Numbering();
        std::ostringstream out;
        for (const auto& s : systems)
        {
            out << s.first;
            for (int room : s.second) out << ' ' << ids[room];
            out << "\r\n";
        }
        for (const auto& pair : halves) out << "HALF " << ids[pair.first] << ' ' << ids[pair.second] << "\r\n";
        if (!signature.empty()) out << "SIGNATURE " << signature << "\r\n";
        return out.str();
    }
};

// Which pairs of rooms are halves of one shared room
static std::vector<std::pair<int, int>> ParseHalves(const std::string& text)
{
    std::vector<std::pair<int, int>> result;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line))
    {
        std::istringstream in(line);
        std::string word;
        int a, b;
        if (in >> word >> a >> b && word == "HALF") result.push_back(std::make_pair(a, b));
    }
    return result;
}

// A short fingerprint of some text (FNV-1a)
static std::string Fingerprint(const std::string& text)
{
    unsigned hash = 2166136261u;
    for (char c : text) hash = (hash ^ (unsigned char)c) * 16777619u;
    std::ostringstream out;
    out << hash;
    return out.str();
}

static std::string ParseSignature(const std::string& text)
{
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line))
    {
        std::istringstream in(line);
        std::string word, value;
        if (in >> word >> value && word == "SIGNATURE") return value;
    }
    return "";
}

// Would the game see the same ship? ids are the systems that are installed now.
static bool SameShip(const Layout& now, const Layout& next, const std::map<int, std::vector<int>>& ids)
{
    if (now.rooms.size() != next.rooms.size() || now.doors.size() != next.doors.size()) return false;
    for (const LRoom& r : now.rooms) if (next.Matching(r) == -1) return false;
    for (const LDoor& d : now.doors)
    {
        bool found = false;
        for (const LDoor& o : next.doors) found = found || (o.x == d.x && o.y == d.y && o.vertical == d.vertical);
        if (!found) return false;
    }
    for (const auto& s : ids)
    {
        auto a = now.systems.find(s.first);
        auto b = next.systems.find(s.first);
        if (a == now.systems.end()) continue;
        if (b == next.systems.end() || a->second.size() != b->second.size()) return false;
        for (size_t i = 0; i < a->second.size(); ++i)
        {
            const LRoom* r = now.Lookup(a->second[i]);
            if (!r || next.Matching(*r) != b->second[i]) return false;
        }
    }
    return true;
}

// When the ship isn't rebuilt, rooms must keep the numbers the game already uses
static void NumberLike(Layout& layout, std::vector<std::pair<int, int>>& halves, const Layout& like)
{
    std::map<int, int> keys;
    for (const LRoom& r : layout.rooms) keys[r.key] = like.Matching(r);
    for (LRoom& r : layout.rooms) r.key = keys[r.key];
    for (auto& s : layout.systems) for (int& room : s.second) room = keys[room];
    for (auto& pair : halves) pair = std::make_pair(keys[pair.first], keys[pair.second]);
}

typedef std::map<std::pair<int, int>, std::pair<int, int>> SlotMap; // (room, slot) -> (room, slot)

// Where each crew spot ends up. oldFile and newFile are what the game loads;
// oldDesign and newDesign are the same ships with shared rooms in one piece.
static SlotMap MapSlots(const Layout& oldFile, const Layout& oldDesign, const Layout& newDesign, const Layout& newFile)
{
    SlotMap result;
    std::map<int, int> ids = newFile.Numbering();
    for (const LRoom& r : oldFile.rooms)
    {
        for (int slot = 0; slot < r.w * r.h; ++slot)
        {
            int x = r.x + slot % r.w, y = r.y + slot / r.w;
            const LRoom* before = oldDesign.Lookup(oldDesign.RoomAt(x, y));
            const LRoom* after = before ? newDesign.Lookup(before->key) : nullptr;
            if (!after) continue; // the room was sold
            int tx = after->x + x - before->x, ty = after->y + y - before->y;
            const LRoom* n = newFile.Lookup(newFile.RoomAt(tx, ty));
            if (n) result[std::make_pair(r.key, slot)] = std::make_pair(ids[n->key], tx - n->x + (ty - n->y) * n->w);
        }
    }
    return result;
}

static std::map<int, std::vector<int>> ParseSystems(const std::string& text)
{
    std::map<int, std::vector<int>> result;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line))
    {
        std::istringstream in(line);
        int id, room;
        if (!(in >> id)) continue;
        while (in >> room) result[id].push_back(room);
    }
    return result;
}
// END LAYOUT MODEL

// ---- Which room each system uses ----

struct BlueprintDesign
{
    bool loaded = false;          // files have been checked
    bool custom = false;          // there is a saved design
    bool originalsStored = false;
    std::map<int, std::vector<int>> original, rooms;
    std::vector<std::pair<int, int>> halves; // pairs of rooms that are one shared room
};
static std::map<std::string, BlueprintDesign> blueprintDesigns;

static std::string LayoutPath(const std::string& ship) { return "hangar_" + ship + ".txt"; }
static std::string SystemsPath(const std::string& ship) { return "hangar_" + ship + "_systems.txt"; }
static std::string LayoutName(ShipBlueprint* bp) { return "data/" + bp->layoutFile + ".txt"; }

static const Layout& OriginalLayout(const std::string& path);
static std::string staleNotice; // shown in the hangar when an old design had to be set aside

// The rooms the blueprint gives each system before any hangar design
static std::map<int, std::vector<int>> PristineRooms(ShipBlueprint* bp)
{
    BlueprintDesign& d = blueprintDesigns[bp->blueprintName];
    if (d.originalsStored) return d.original;
    std::map<int, std::vector<int>> result;
    for (auto& entry : bp->systemInfo) result[entry.first] = entry.second.location;
    return result;
}

// Identifies the ship as the loaded mods define it, so a design made under other mods is noticed
static std::string DesignSignature(ShipBlueprint* bp)
{
    const Layout& original = OriginalLayout(LayoutName(bp));
    if (original.rooms.empty()) return "";
    std::ostringstream text;
    text << original.LayoutText();
    for (const auto& s : PristineRooms(bp))
    {
        text << s.first << ':';
        for (int room : s.second) text << room << ',';
        text << ';';
    }
    return Fingerprint(text.str());
}

static void SetAside(const std::string& path)
{
    std::string old = path + ".old";
    std::remove(old.c_str());
    std::rename(path.c_str(), old.c_str());
}

static void ApplySystemRooms(ShipBlueprint* bp)
{
    std::string name = bp->blueprintName;
    BlueprintDesign& d = blueprintDesigns[name];
    if (!d.loaded)
    {
        d.rooms.clear();
        d.halves.clear();
        std::ifstream layout(LayoutPath(name).c_str());
        std::ifstream file(SystemsPath(name).c_str());
        d.custom = layout && file;
        if (d.custom)
        {
            std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            std::string layoutText((std::istreambuf_iterator<char>(layout)), std::istreambuf_iterator<char>());
            d.rooms = ParseSystems(text);
            d.halves = ParseHalves(text);

            // A design made for other mods (or other versions of them) could point at rooms
            // that no longer exist. Set it aside instead of crashing the game.
            Layout saved;
            bool stale = !saved.Parse(layoutText);
            std::string signature = ParseSignature(text);
            if (!stale && !signature.empty())
            {
                std::string now = DesignSignature(bp);
                stale = !now.empty() && now != signature;
            }
            if (!stale)
            {
                std::map<int, std::vector<int>> all = PristineRooms(bp);
                for (const auto& s : d.rooms) all[s.first] = s.second;
                for (const auto& s : all) for (int room : s.second) stale = stale || !saved.Lookup(room);
            }
            if (stale)
            {
                hs_log_file("LayoutReload: the saved design for %s doesn't match the loaded mods, setting it aside\n", name.c_str());
                SetAside(LayoutPath(name));
                SetAside(SystemsPath(name));
                staleNotice = "An old design for this ship didn't match your mods, so it was set aside (.old files).";
                d.custom = false;
                d.rooms.clear();
                d.halves.clear();
            }
        }
        if (d.custom) hangarLayoutOwners[LayoutName(bp)] = name;
        if (!d.custom)
        {
            auto owner = hangarLayoutOwners.find(LayoutName(bp));
            if (owner != hangarLayoutOwners.end() && owner->second == name) hangarLayoutOwners.erase(owner);
        }
        d.loaded = true;
    }

    // Ships that were never edited are left completely alone
    if (!d.custom && !d.originalsStored) return;
    if (!d.originalsStored)
    {
        for (auto& entry : bp->systemInfo) d.original[entry.first] = entry.second.location;
        d.originalsStored = true;
    }
    for (auto& entry : bp->systemInfo)
    {
        auto custom = d.rooms.find(entry.first);
        entry.second.location = custom != d.rooms.end() ? custom->second : d.original[entry.first];
    }
}

HOOK_METHOD(BlueprintManager, GetShipBlueprint, (const std::string& name, int sector) -> ShipBlueprint*)
{
    LOG_HOOK("HOOK_METHOD -> BlueprintManager::GetShipBlueprint -> Begin (LayoutReload.cpp)\n")
    ShipBlueprint* bp = super(name, sector);
    if (bp && bp->blueprintName == name) ApplySystemRooms(bp);
    return bp;
}

HOOK_METHOD(ShipManager, CreateSystems, () -> int)
{
    LOG_HOOK("HOOK_METHOD -> ShipManager::CreateSystems -> Begin (LayoutReload.cpp)\n")
    if (iShipId == 0)
    {
        ShipBlueprint* bp = G_->GetBlueprints()->GetShipBlueprint(myBlueprint.blueprintName, -1);
        if (bp && bp->blueprintName == myBlueprint.blueprintName && blueprintDesigns[bp->blueprintName].custom)
        {
            for (auto& entry : myBlueprint.systemInfo)
            {
                auto info = bp->systemInfo.find(entry.first);
                if (info != bp->systemInfo.end()) entry.second.location = info->second.location;
            }
        }
    }
    return super();
}

// ---- Hull and evasion ----

static std::map<std::string, Layout> originalLayouts; // layout path -> the ship as it came

static const Layout& OriginalLayout(const std::string& path)
{
    auto found = originalLayouts.find(path);
    if (found != originalLayouts.end()) return found->second;

    int previousShip = hangarBuildingShip;
    hangarBuildingShip = 1; // asks for the unedited layout
    char* raw = G_->GetResources()->LoadFile(path);
    hangarBuildingShip = previousShip;

    Layout& layout = originalLayouts[path];
    if (raw)
    {
        if (!layout.Parse(raw)) layout = Layout();
        delete [] raw;
    }
    return layout;
}

static int LiveMaxHull(ShipManager* ship)
{
    std::set<int> reinforced;
    for (ShipSystem* sys : ship->vSystemList)
    {
        if (sys->GetId() == 1 || sys->GetId() == 6) reinforced.insert(sys->roomId);
    }
    int total = 0;
    for (Room* room : ship->ship.vRoomList)
    {
        total += (room->rect.w / 35) * (room->rect.h / 35) * (reinforced.count(room->iRoomId) ? 3 : 1);
    }
    return total;
}

// Set the maximum to match the rooms, keeping the same amount of damage
static void KeepDamage(ShipManager* ship, int damage)
{
    int max = LiveMaxHull(ship);
    if (max <= 0) return;
    if (damage < 0) damage = 0;
    ship->ship.hullIntegrity.second = max;
    ship->ship.hullIntegrity.first = max - damage > 0 ? max - damage : 1;
    playerVariables["ft_hull_set"] = 1;
    playerVariables["ft_damage"] = max - ship->ship.hullIntegrity.first;
}

// Keep the player's maximum hull matching the rooms, without repairing or adding damage
static void SyncHull()
{
    WorldManager* world = G_->GetWorld();
    if (!world || !world->bStartedGame || !world->playerShip) return;
    ShipManager* ship = world->playerShip->shipManager;
    int max = LiveMaxHull(ship);
    int current = ship->ship.hullIntegrity.first;
    if (max <= 0 || current <= 0) return;

    bool known = playerVariables["ft_hull_set"] == 1;
    if (!known || ship->ship.hullIntegrity.second != max)
    {
        // The game resets the maximum when loading or rebuilding, so use the damage we remember
        int damage = known ? playerVariables["ft_damage"] : ship->ship.hullIntegrity.second - current;
        KeepDamage(ship, damage);
    }
    playerVariables["ft_damage"] = ship->ship.hullIntegrity.second - ship->ship.hullIntegrity.first;
}

HOOK_METHOD(ShipManager, GetDodgeFactor, () -> int)
{
    LOG_HOOK("HOOK_METHOD -> ShipManager::GetDodgeFactor -> Begin (LayoutReload.cpp)\n")
    int evasion = super();
    if (iShipId != 0 || evasion <= 0) return evasion;

    const Layout& original = OriginalLayout("data/" + myBlueprint.layoutFile + ".txt");
    if (original.rooms.empty()) return evasion;
    int drag = 0;
    for (Room* room : ship.vRoomList) drag += Layout::RoomDrag((room->rect.w / 35) * (room->rect.h / 35));
    // The two halves of a shared room count as the one 2x2 they are (5, not 3 + 3)
    auto saved = blueprintDesigns.find(myBlueprint.blueprintName);
    if (saved != blueprintDesigns.end()) drag -= (int)saved->second.halves.size();
    int penalty = drag - original.Drag(); // only space beyond what the ship came with
    if (penalty > 0) evasion -= penalty;
    return evasion > 0 ? evasion : 0;
}

// ---- State that the rebuild would otherwise reset ----

struct SavedCrew
{
    std::string name, species;
    float health;
    int roomId, slotId;
    decltype(CrewMember::savedPosition) station;
    decltype(CrewBlueprint::skillLevel) skillLevel;
    decltype(CrewMember::skillsEarned) skillsEarned;
};

struct SavedSystem { int level, power, damage, locks; float lockTime; };
struct SavedWeapon { std::string name; bool powered, autoFiring; std::pair<float, float> cooldown; int chargeLevel; };
struct SavedDrone { std::string name; bool powered; };

struct SavedShip
{
    std::vector<SavedCrew> crew;
    std::map<std::pair<int, int>, SavedSystem> systems; // (system id, copy number for artillery)
    std::vector<SavedWeapon> weapons;
    std::vector<SavedDrone> drones;
    int hull, droneParts;
    bool autoFire;
};

static bool IsOwnCrew(CrewMember* crew)
{
    return crew->iShipId == 0 && !crew->IsDrone();
}

// Situations the save/restore cannot handle, so nothing is touched
static bool SafeToReload(ShipManager* ship)
{
    if (PowerManager::GetPowerManager(0)->batteryPower.second > 0)
    {
        hs_log_file("LayoutReload: wait for the backup battery to finish\n");
        return false;
    }
    for (CrewMember* crew : ship->vCrewList)
    {
        if (crew->iShipId != 0)
        {
            hs_log_file("LayoutReload: there are intruders on board\n");
            return false;
        }
        if (!crew->IsDrone() && crew->IsDead())
        {
            hs_log_file("LayoutReload: wait for crew to finish dying or cloning\n");
            return false;
        }
    }
    return true;
}

static SavedShip SaveShipState(ShipManager* ship, bool autoFire)
{
    SavedShip state;
    state.autoFire = autoFire;
    state.hull = ship->ship.hullIntegrity.first;
    state.droneParts = ship->GetDroneCount();

    for (CrewMember* crew : ship->vCrewList)
    {
        if (!IsOwnCrew(crew)) continue;
        SavedCrew c;
        c.name = crew->blueprint.crewName.GetText();
        c.species = crew->species;
        c.health = crew->health.first;
        c.roomId = crew->currentSlot.roomId;
        c.slotId = crew->currentSlot.slotId;
        c.station = crew->savedPosition;
        c.skillLevel = crew->blueprint.skillLevel;
        c.skillsEarned = crew->skillsEarned;
        state.crew.push_back(c);
    }

    std::map<int, int> copies;
    for (ShipSystem* sys : ship->vSystemList)
    {
        int id = sys->GetId();
        SavedSystem saved;
        saved.level = sys->powerState.second;
        saved.power = sys->powerState.first;
        saved.damage = sys->healthState.second - sys->healthState.first;
        saved.locks = sys->iLockCount;
        saved.lockTime = sys->lockTimer.currTime;
        state.systems[std::make_pair(id, copies[id]++)] = saved;
    }

    if (ship->weaponSystem)
    {
        for (ProjectileFactory* w : ship->weaponSystem->weapons)
        {
            state.weapons.push_back({w->blueprint->name, w->powered, w->autoFiring, w->cooldown, w->chargeLevel});
        }
    }
    if (ship->droneSystem)
    {
        for (Drone* d : ship->droneSystem->drones) state.drones.push_back({d->blueprint->name, d->powered});
    }
    return state;
}

static bool PlaceCrew(CrewMember* crew, int roomId, int slotId)
{
    ShipGraph* graph = ShipGraph::GetShipInfo(0);
    if (roomId < 0 || roomId >= (int)graph->rooms.size()) return false;
    Room* room = graph->rooms[roomId];
    if (slotId < 0 || slotId >= (int)room->slots[0].size() || room->slots[0][slotId]) return false;

    room->FillSlot(slotId, false);
    Point pos = graph->GetSlotWorldPosition(slotId, roomId);
    crew->x = pos.x;
    crew->y = pos.y;
    crew->goal_x = pos.x;
    crew->goal_y = pos.y;
    crew->crewAnim->lastPosition.x = pos.x;
    crew->crewAnim->lastPosition.y = pos.y;
    crew->iRoomId = roomId;
    crew->currentSlot.roomId = roomId;
    crew->currentSlot.slotId = slotId;
    crew->currentSlot.worldLocation = pos;
    crew->ClearPath();
    return true;
}

static void FreeSlot(CrewMember* crew)
{
    ShipGraph* graph = ShipGraph::GetShipInfo(0);
    int room = crew->currentSlot.roomId, slot = crew->currentSlot.slotId;
    if (room >= 0 && room < (int)graph->rooms.size() && slot >= 0 && slot < (int)graph->rooms[room]->slots[0].size())
    {
        crew->EmptySlot();
    }
}

// Called before the rebuild so crew hold nothing that is about to disappear
static void DetachCrew(ShipManager* ship)
{
    for (CrewMember* crew : ship->vCrewList)
    {
        if (!IsOwnCrew(crew)) continue;
        crew->ClearPath();
        FreeSlot(crew);
        crew->last_door = nullptr;
        crew->blockingDoor = nullptr;
        crew->currentRepair = nullptr;
        crew->currentSystem = nullptr;
        crew->iRoomId = 0; // room 0 exists in every layout
        crew->currentSlot.roomId = 0;
        crew->currentSlot.slotId = -1;
    }
}

static std::pair<int, int> NewSpot(const SlotMap& spots, int room, int slot)
{
    auto it = spots.find(std::make_pair(room, slot));
    return it == spots.end() ? std::make_pair(-1, -1) : it->second;
}

static void RestoreCrew(ShipManager* ship, const SavedShip& state, const SlotMap& spots)
{
    std::vector<CrewMember*> crewList;
    for (CrewMember* crew : ship->vCrewList)
    {
        if (IsOwnCrew(crew)) crewList.push_back(crew);
    }
    if (crewList.size() != state.crew.size()) hs_log_file("LayoutReload: WARNING crew count changed\n");

    // Free every slot first so crew don't block each other's old places
    for (CrewMember* crew : crewList) FreeSlot(crew);

    std::vector<bool> used(state.crew.size(), false);
    std::vector<CrewMember*> unplaced;
    for (CrewMember* crew : crewList)
    {
        std::string name = crew->blueprint.crewName.GetText();
        bool matched = false, placed = false;
        for (size_t i = 0; i < state.crew.size() && !matched; ++i)
        {
            const SavedCrew& c = state.crew[i];
            if (used[i] || c.name != name || c.species != crew->species) continue;
            used[i] = matched = true;
            crew->blueprint.skillLevel = c.skillLevel;
            crew->skillsEarned = c.skillsEarned;
            crew->health.first = c.health;
            crew->savedPosition = c.station;
            std::pair<int, int> station = NewSpot(spots, c.station.roomId, c.station.slotId);
            crew->savedPosition.roomId = station.first;
            crew->savedPosition.slotId = station.second;
            if (station.first != -1) crew->savedPosition.worldLocation = ShipGraph::GetShipInfo(0)->GetSlotWorldPosition(station.second, station.first);
            std::pair<int, int> spot = NewSpot(spots, c.roomId, c.slotId);
            placed = PlaceCrew(crew, spot.first, spot.second);
        }
        if (!matched) hs_log_file("LayoutReload: WARNING could not match a crew member\n");
        if (!placed) unplaced.push_back(crew);
    }

    // Anyone whose room is gone takes the first free spot
    ShipGraph* graph = ShipGraph::GetShipInfo(0);
    for (CrewMember* crew : unplaced)
    {
        bool placed = false;
        for (int room = 0; room < (int)graph->rooms.size() && !placed; ++room)
        {
            for (int slot = 0; slot < (int)graph->rooms[room]->slots[0].size() && !placed; ++slot)
            {
                placed = PlaceCrew(crew, room, slot);
            }
        }
    }
}

static void RestorePowerAndDamage(ShipManager* ship, const SavedShip& state)
{
    // Put system upgrades back: the rebuilt systems start at the blueprint's level
    std::map<int, int> levelCopies;
    for (ShipSystem* sys : ship->vSystemList)
    {
        int id = sys->GetId();
        auto it = state.systems.find(std::make_pair(id, levelCopies[id]++));
        if (it == state.systems.end()) continue;
        sys->powerState.second = sys->healthState.second;
        if (it->second.level > sys->powerState.second) sys->UpgradeSystem(it->second.level - sys->powerState.second);
        if (sys->powerState.second != it->second.level)
        {
            hs_log_file("LayoutReload: WARNING system %d is level %d, expected %d\n", id, sys->powerState.second, it->second.level);
        }
    }

    // Start from nothing powered
    if (ship->weaponSystem)
    {
        for (ProjectileFactory* w : ship->weaponSystem->weapons)
        {
            if (w->powered) ship->DePowerWeapon(w, false);
        }
    }
    if (ship->droneSystem)
    {
        for (Drone* d : ship->droneSystem->drones)
        {
            if (d->powered) ship->DePowerDrone(d, false);
        }
    }
    for (ShipSystem* sys : ship->vSystemList)
    {
        if (!sys->bNeedsPower) continue;
        while (sys->powerState.first > 0 && sys->DecreasePower(false)) {}
    }

    // Ordinary systems
    std::map<int, int> copies;
    for (ShipSystem* sys : ship->vSystemList)
    {
        int id = sys->GetId();
        auto it = state.systems.find(std::make_pair(id, copies[id]++));
        if (it == state.systems.end() || !sys->bNeedsPower) continue;
        if (id == SYS_WEAPONS || id == SYS_DRONES) continue;
        while (sys->powerState.first < it->second.power)
        {
            if (!sys->IncreasePower(1, false)) break;
        }
    }

    // Weapons and drones are powered one item at a time
    if (ship->weaponSystem)
    {
        auto& weapons = ship->weaponSystem->weapons;
        for (size_t i = 0; i < weapons.size() && i < state.weapons.size(); ++i)
        {
            const SavedWeapon& saved = state.weapons[i];
            if (weapons[i]->blueprint->name != saved.name) continue;
            if (saved.powered) ship->PowerWeapon(weapons[i], false, false);
            weapons[i]->autoFiring = saved.autoFiring;
            weapons[i]->cooldown = saved.cooldown;
            weapons[i]->chargeLevel = saved.chargeLevel;
        }
    }
    if (ship->droneSystem)
    {
        auto& drones = ship->droneSystem->drones;
        for (size_t i = 0; i < drones.size() && i < state.drones.size(); ++i)
        {
            if (drones[i]->blueprint->name != state.drones[i].name) continue;
            if (state.drones[i].powered) ship->PowerDrone(drones[i], -1, false, false);
        }
    }
    // Powering drones again may have used drone parts
    ship->ModifyDroneCount(state.droneParts - ship->GetDroneCount());

    // Damage and ion locks go on last
    copies.clear();
    for (ShipSystem* sys : ship->vSystemList)
    {
        int id = sys->GetId();
        auto it = state.systems.find(std::make_pair(id, copies[id]++));
        if (it == state.systems.end()) continue;
        if (it->second.damage > 0) sys->AddDamage(it->second.damage);
        if (it->second.locks > 0)
        {
            sys->AddLock(it->second.locks);
            sys->lockTimer.currTime = it->second.lockTime;
        }
    }
    ship->ship.hullIntegrity.first = state.hull;
}

static bool ReloadShip(ShipManager* ship)
{
    WorldManager* world = G_->GetWorld();
    std::string name = ship->myBlueprint.blueprintName;
    ShipBlueprint* bp = G_->GetBlueprints()->GetShipBlueprint(name, -1);

    // The rebuild creates the blueprint's starting weapons and drones, so
    // temporarily list what is equipped now. Otherwise sold starting items come back.
    std::vector<std::string> oldWeapons = bp->weapons;
    std::vector<std::string> oldDrones = bp->drones;
    int oldWeaponCount = bp->weaponCount;
    int oldDroneCount = bp->droneCount;

    bp->weapons.clear();
    if (ship->weaponSystem)
    {
        for (ProjectileFactory* weapon : ship->weaponSystem->weapons) bp->weapons.push_back(weapon->blueprint->name);
    }
    bp->drones.clear();
    if (ship->droneSystem)
    {
        for (Drone* drone : ship->droneSystem->drones) bp->drones.push_back(drone->blueprint->name);
    }
    bp->weaponCount = bp->weapons.size();
    bp->droneCount = bp->drones.size();

    // SwitchShipTransfer refuses to switch to the same ship, so rename the current one first
    ship->myBlueprint.blueprintName = "LAYOUT_RELOAD";
    bool ok = world->SwitchShipTransfer(name, 1);
    if (!ok) ship->myBlueprint.blueprintName = name;

    bp->weapons = oldWeapons;
    bp->drones = oldDrones;
    bp->weaponCount = oldWeaponCount;
    bp->droneCount = oldDroneCount;

    ship->myBlueprint.weapons = oldWeapons;
    ship->myBlueprint.drones = oldDrones;
    ship->myBlueprint.weaponCount = oldWeaponCount;
    ship->myBlueprint.droneCount = oldDroneCount;

    hs_log_file(ok ? "LayoutReload: rebuilt the ship\n" : "LayoutReload: reload failed\n");
    return ok;
}


// ---- Editor screen ----

enum Tool { TOOL_MOVE, TOOL_ADD, TOOL_SELL, TOOL_DOORS, TOOL_SYSTEMS, TOOL_SHOP, TOOL_COUNT };
static const char* toolNames[TOOL_COUNT] = {"MOVE", "ADD ROOM", "SELL ROOM", "DOORS", "SYSTEMS", "SHOP"};

// Rooms on the ADD page
struct RoomShape { int w, h; };
static const int SHAPE_COUNT = 7;
static const RoomShape roomShapes[SHAPE_COUNT] = {{2, 2}, {2, 1}, {1, 2}, {3, 2}, {2, 3}, {3, 1}, {1, 3}};
static int addShape = 0;
static int shopPage = 0;         // 0 buy systems, 1 sell systems, 2 buy augments, 3 sell augments
static int augPage = 0;          // which screen of augments
static std::string confirmAug;   // augment waiting for a second click
static bool SellPage() { return shopPage == 1 || shopPage == 3; }
static bool AugmentPage() { return shopPage >= 2; }
static bool repairOpen = false;  // the repair bill, shown before the hangar when the hull is damaged
static int heldSystem = -1, heldFrom = -1; // an installed system picked up, and its room
static Layout currentFile;       // the layout the game is using now, in hangar squares

static bool editorOpen = false;
static Layout design;
static Layout loadedDesign;     // the ship as it is now, used to work out the price
static std::map<int, std::vector<int>> reservedRooms;     // rooms kept for systems the ship doesn't own
static std::map<int, std::pair<int, int>> systemShapes;   // room size each system needs
static std::vector<int> waiting;                          // bought systems not installed yet
static int heldNew = -1;                                  // bought system picked from the list
static int confirmSell = -1;                              // shop button waiting for a second click
static const int TRAY_X = 1072, TRAY_Y = 150, TRAY_W = 196, TRAY_STEP = 44;
static int tool = TOOL_MOVE;
static int held = -1;           // room picked up or selected
static int cols = 0, rows = 0;   // hangar size: the ship plus one square on every side
static int openX = 0, openY = 0; // added to the layout to centre it in the hangar
static std::string message;

// ---- Visual effects ----
struct Flash { int x, y, w, h; float r, g, b; long long start; };  // an outline that spreads and fades
struct Popup { int x, y; std::string text; float r, g, b; long long start; }; // rising price text
static std::vector<Flash> flashes;
static std::vector<Popup> popups;
static long long openedAt = 0, refusedAt = 0, bannerAt = 0;
static std::string bannerText;
static bool refused = false;

static long long Now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The game's own sound effects
static void HangarSound(const std::string& name)
{
    G_->GetSoundControl()->PlaySoundMix(name, -1.f, false);
}

// Welding sparks and debris
struct Spark { float x, y, vx, vy, gravity, r, g, b; long long start; int life, size; };
static std::vector<Spark> sparks;
static int hoveredButton = 0, lastHoveredButton = 0;
static float shownCost = 0.f;
static long long lastWeld = 0;

static float Random(float low, float high)
{
    return low + (high - low) * (std::rand() % 1000) / 1000.f;
}

static void Burst(int x, int y, int count, float r, float g, float b, float speed = 160.f, float gravity = 320.f)
{
    for (int i = 0; i < count && sparks.size() < 500; ++i)
    {
        float angle = Random(0.f, 6.283f), v = Random(0.3f, 1.f) * speed;
        Spark spark = {(float)x, (float)y, std::cos(angle) * v, std::sin(angle) * v - speed * 0.3f, gravity, r, g, b,
                       Now(), 300 + std::rand() % 400, 2 + std::rand() % 3};
        sparks.push_back(spark);
    }
}

static void Refuse(const std::string& why)
{
    HangarSound("powerUpFail");
    message = why;
    refused = true;
    refusedAt = Now();
}

static void Banner(const std::string& text)
{
    bannerText = text;
    bannerAt = Now();
}

static int TILE = 40, GRID_X = 0, GRID_Y = 0;
static const int TOOL_X = 231, TOOL_Y = 100, TOOL_W = 128, TOOL_STEP = 138, BUTTON_H = 30;
static const int SUB_Y = 142, SHAPE_X = 230, SHAPE_W = 112, SHAPE_STEP = 118, TAB_X = 235, TAB_W = 190, TAB_STEP = 205;
static const int PAGE_SIZE = 12, PAGER_Y = 444, PREV_X = 480, NEXT_X = 680, PAGER_W = 120;
static const int CARD_X = 235, CARD_Y = 214, CARD_W = 260, CARD_H = 48, CARD_STEP_X = 275, CARD_STEP_Y = 58;
static const int BOTTOM_Y = 604, APPLY_X = 330, CANCEL_X = 560, RESET_X = 790, BOTTOM_W = 160;

static bool Inside(Point p, int x, int y, int w, int h)
{
    return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h;
}

static bool CanUseHangar(CommandGui* gui)
{
    WorldManager* world = G_->GetWorld();
    if (!world || !world->bStartedGame || !world->playerShip) return false;
    ShipManager* ship = world->playerShip->shipManager;
    ShipManager* other = ship->current_target;
    if (ship->bJumping || (other && other->_targetable.hostile && !other->bDestroyed)) return false;
    if (gui->menuBox.bOpen || gui->inputBox.bOpen || gui->gameOverScreen.bOpen ||
        gui->writeErrorDialog.bOpen || gui->choiceBox.bOpen) return false;
    for (auto window : gui->focusWindows)
    {
        if (window->bOpen) return false;
    }
    return true;
}

static ShipBlueprint* PlayerBlueprint()
{
    const std::string& name = G_->GetWorld()->playerShip->shipManager->myBlueprint.blueprintName;
    ShipBlueprint* bp = G_->GetBlueprints()->GetShipBlueprint(name, -1);
    return bp && bp->blueprintName == name ? bp : nullptr;
}

static std::string CurrentLayoutText(ShipBlueprint* bp)
{
    // Ask for it the same way building the player's ship would
    int previousShip = hangarBuildingShip;
    std::string previousBlueprint = hangarBuildingBlueprint;
    hangarBuildingShip = 0;
    hangarBuildingBlueprint = bp->blueprintName;
    char* raw = G_->GetResources()->LoadFile(LayoutName(bp));
    hangarBuildingShip = previousShip;
    hangarBuildingBlueprint = previousBlueprint;

    if (!raw) return "";
    std::string text(raw);
    delete [] raw;
    return text;
}

// Looked up in the system list, which is safe for any id number
static bool Owns(ShipManager* ship, int id)
{
    for (ShipSystem* sys : ship->vSystemList) if (sys->GetId() == id) return true;
    return false;
}

// Highest system id tracked. Vanilla ends at 15; Hyperspace adds 20 (temporal) and custom systems from 21.
static const int MAX_SYSTEM_ID = 100;

static std::string Var(const char* prefix, int id)
{
    std::ostringstream out;
    out << prefix << id;
    return out.str();
}

// Systems waiting for a room still count towards the limit
static bool UnderSystemLimit(ShipManager* ship, int systemId)
{
    if (ship->SystemWillReplace(systemId) != -1) return true;
    bool sub = ShipSystem::IsSubsystem(systemId);
    int count = 0;
    for (ShipSystem* sys : ship->vSystemList) if (ShipSystem::IsSubsystem(sys->GetId()) == sub) ++count;
    for (int id = 0; id < MAX_SYSTEM_ID; ++id)
    {
        auto it = playerVariables.find(Var("ft_new_", id));
        if (it != playerVariables.end() && it->second == 1 && ShipSystem::IsSubsystem(id) == sub) ++count;
    }
    CustomShipDefinition& def = CustomShipSelect::GetInstance()->GetDefinition(ship->myBlueprint.blueprintName);
    return count < (sub ? def.subsystemLimit : def.systemLimit);
}

// Bought, but not given a room yet (saved with the run)
static bool IsWaiting(int id)
{
    auto it = playerVariables.find(Var("ft_new_", id));
    return it != playerVariables.end() && it->second == 1;
}

// The room size each system has on the ship as it came
static void LoadSystemShapes(ShipBlueprint* bp)
{
    const Layout& original = OriginalLayout(LayoutName(bp));
    systemShapes.clear();
    if (original.rooms.empty()) return;

    BlueprintDesign& d = blueprintDesigns[bp->blueprintName];
    for (auto& entry : bp->systemInfo)
    {
        std::vector<int> rooms = d.originalsStored ? d.original[entry.first] : entry.second.location;
        if (rooms.empty()) continue;
        const LRoom* room = original.Lookup(rooms[0]);
        if (room) systemShapes[entry.first] = std::make_pair(room->w, room->h);
    }
}

static bool RoomFits(const LRoom& r, int systemId)
{
    auto shape = systemShapes.find(systemId);
    return shape == systemShapes.end() || Layout::Fits(r.w, r.h, shape->second.first, shape->second.second);
}

// Price of the design. Giving a bought system its first room is free.
static int Price(const Layout& layout)
{
    Layout before = loadedDesign;
    for (int id : waiting)
    {
        auto placed = layout.systems.find(id);
        if (placed != layout.systems.end()) before.systems[id] = placed->second;
    }
    return layout.Cost(before);
}

// Every system needs a valid room in the saved file, owned or not
static void AddReservedRooms(Layout& out)
{
    const Layout owned = out;
    for (const auto& entry : reservedRooms)
    {
        if (out.systems.count(entry.first)) continue;
        std::vector<int> rooms;
        for (int key : entry.second)
        {
            const LRoom* r = out.Lookup(key);
            if (!r || !RoomFits(*r, entry.first))
            {
                int fallback = -1;
                for (const LRoom& other : out.rooms)
                {
                    if (!RoomFits(other, entry.first)) continue;
                    if (fallback == -1) fallback = other.key;
                    if (!owned.HasSystem(other.key)) { fallback = other.key; break; }
                }
                key = fallback != -1 ? fallback : out.rooms[0].key;
            }
            rooms.push_back(key);
        }
        out.systems[entry.first] = rooms;
    }

    // Systems that shared a room on the ship as it came stay together. A clone bay replaces a
    // medbay in place, and other mods do the same. A system the player doesn't own follows its partner.
    ShipBlueprint* bp = PlayerBlueprint();
    if (!bp) return;
    const std::map<int, std::vector<int>> pristine = PristineRooms(bp);
    for (const auto& entry : reservedRooms)
    {
        auto mine = pristine.find(entry.first);
        auto placed = out.systems.find(entry.first);
        if (mine == pristine.end() || placed == out.systems.end()) continue;
        for (size_t k = 0; k < mine->second.size() && k < placed->second.size(); ++k)
        {
            for (const auto& partner : owned.systems)
            {
                auto theirs = pristine.find(partner.first);
                if (theirs == pristine.end() || partner.first == entry.first) continue;
                for (size_t m = 0; m < theirs->second.size() && m < partner.second.size(); ++m)
                {
                    if (theirs->second[m] == mine->second[k]) placed->second[k] = partner.second[m];
                }
            }
        }
    }
}

static void OpenEditor()
{
    ShipBlueprint* bp = PlayerBlueprint();
    if (!bp) return;
    design = Layout();
    if (!design.Parse(CurrentLayoutText(bp))) return;
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    design.systems.clear();
    reservedRooms.clear();
    waiting.clear();
    for (auto& entry : bp->systemInfo)
    {
        if (!entry.second.location.empty()) design.systems[entry.first] = entry.second.location;
    }
    LoadSystemShapes(bp);
    design.shapes = systemShapes;

    // The game's rooms as they are, then with shared rooms put back in one piece
    currentFile = design;
    for (const auto& pair : blueprintDesigns[bp->blueprintName].halves) design.Merge(pair.first, pair.second);

    // Only systems the ship owns are shown; the others keep their room in the background
    for (auto& entry : bp->systemInfo)
    {
        int id = entry.first;
        if (!design.systems.count(id) || Owns(ship, id)) continue;
        reservedRooms[id] = design.systems[id];
        design.systems.erase(id);
        design.lower.erase(id);
        if (IsWaiting(id)) waiting.push_back(id);
    }
    heldNew = -1;
    heldSystem = -1;

    // Two squares wider and taller than the ship, with the ship in the middle
    int left, top, right, bottom;
    design.Bounds(left, top, right, bottom);
    cols = right - left + 2;
    rows = bottom - top + 2;
    openX = 1 - left;
    openY = 1 - top;
    design.Shift(openX, openY);
    currentFile.Shift(openX, openY);
    loadedDesign = design;

    TILE = 40;
    if (800 / cols < TILE) TILE = 800 / cols;
    if (292 / rows < TILE) TILE = 292 / rows;
    GRID_X = 640 - cols * TILE / 2;
    GRID_Y = 188 + (292 - rows * TILE) / 2;

    flashes.clear();
    popups.clear();
    confirmSell = -1;
    openedAt = Now();
    sparks.clear();
    shownCost = 0.f;
    hoveredButton = lastHoveredButton = 0;
    HangarSound("powerUpSystem");
    refusedAt = 0;
    bannerAt = 0;
    repairOpen = false;
    tool = TOOL_MOVE;
    addShape = 0;
    shopPage = 0;
    augPage = 0;
    confirmAug.clear();
    held = -1;
    message = "Click a room to pick it up, then click where its top-left corner goes.";
    if (!staleNotice.empty())
    {
        message = staleNotice;
        staleNotice.clear();
    }
    editorOpen = true;
}

static int HullDamage()
{
    const std::pair<int, int>& hull = G_->GetWorld()->playerShip->shipManager->ship.hullIntegrity;
    return hull.second > hull.first ? hull.second - hull.first : 0;
}

// What a store in this sector charges for each point of hull
static int RepairRate()
{
    int level = G_->GetWorld()->starMap.worldLevel;
    int rate = level > 5 ? 4 : level > 2 ? 3 : 2;
    // Captain's Edition: the Hull Repair Kit halves the price (rounded up)
    if (G_->GetWorld()->playerShip->shipManager->HasAugmentation("AE_REPAIR_KIT")) rate = (rate + 1) / 2;
    return rate;
}

static int RepairCost() { return HullDamage() * RepairRate(); }

// The hull has to be repaired before the hangar will work on the ship
static void EnterHangar()
{
    SyncHull();
    if (!HullDamage())
    {
        OpenEditor();
        return;
    }
    flashes.clear();
    popups.clear();
    sparks.clear();
    bannerAt = 0;
    refusedAt = 0;
    openedAt = Now();
    hoveredButton = lastHoveredButton = 0;
    message = "The hangar only refits ships with a repaired hull.";
    repairOpen = true;
    editorOpen = true;
    HangarSound("moreInfoOn");
}

// Rebuild the ship from the files on disk, keeping its current condition
static bool RebuildShip(const SlotMap& spots)
{
    CommandGui* gui = G_->GetWorld()->commandGui;
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    SavedShip state = SaveShipState(ship, gui->combatControl.weapControl.autoFiring);
    int damage = ship->ship.hullIntegrity.second - ship->ship.hullIntegrity.first;

    // The rebuild may not keep augments, so hold on to them
    ShipInfo augments = *G_->GetShipInfo(false);

    std::string name = ship->myBlueprint.blueprintName;
    blueprintDesigns[name].loaded = false; // read the files again
    ShipBlueprint* bp = G_->GetBlueprints()->GetShipBlueprint(name, -1);

    DetachCrew(ship);
    if (!ReloadShip(ship))
    {
        SlotMap same;
        for (const SavedCrew& c : state.crew)
        {
            same[std::make_pair(c.roomId, c.slotId)] = std::make_pair(c.roomId, c.slotId);
            same[std::make_pair(c.station.roomId, c.station.slotId)] = std::make_pair(c.station.roomId, c.station.slotId);
        }
        RestoreCrew(ship, state, same);
        return false;
    }

    *G_->GetShipInfo(false) = augments;
    CustomAugmentManager::GetInstance()->UpdateAugments(0);

    std::map<int, int> copies;
    for (ShipSystem* sys : ship->vSystemList)
    {
        int id = sys->GetId();
        int copy = copies[id]++;
        auto info = bp->systemInfo.find(id);
        if (info != bp->systemInfo.end() && copy < (int)info->second.location.size() && sys->roomId != info->second.location[copy])
        {
            hs_log_file("LayoutReload: WARNING system %d is in room %d, expected %d\n", id, sys->roomId, info->second.location[copy]);
        }
    }

    // Crew go back first so that Zoltan power is in place before systems are powered
    RestoreCrew(ship, state, spots);
    G_->GetWorld()->playerShip->OnLoop();
    RestorePowerAndDamage(ship, state);
    KeepDamage(ship, damage); // now, not a frame later
    gui->combatControl.weapControl.autoFiring = state.autoFire;
    return true;
}

static bool WriteText(const std::string& path, const std::string& text)
{
    std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    return (bool)out;
}

struct FileBackup { bool existed; std::string text; };

static FileBackup BackUp(const std::string& path)
{
    std::ifstream file(path.c_str(), std::ios::binary);
    FileBackup backup = {(bool)file, ""};
    if (file) backup.text.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return backup;
}

static void PutBack(const std::string& ship, const FileBackup& layout, const FileBackup& systems)
{
    if (layout.existed) WriteText(LayoutPath(ship), layout.text);
    else std::remove(LayoutPath(ship).c_str());
    if (systems.existed) WriteText(SystemsPath(ship), systems.text);
    else std::remove(SystemsPath(ship).c_str());
    blueprintDesigns[ship].loaded = false; // read the files again
    G_->GetBlueprints()->GetShipBlueprint(ship, -1);
}

// Install the bought systems that were given a room
static void InstallPlaced(const std::vector<int>& placed)
{
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    ShipBlueprint* bp = PlayerBlueprint();
    if (!bp || placed.empty()) return;
    for (int id : placed)
    {
        auto info = bp->systemInfo.find(id);
        if (info == bp->systemInfo.end()) continue;
        ship->myBlueprint.systemInfo[id].location = info->second.location;
        // Mark it as owned first, so it isn't taken away again
        playerVariables[Var("ft_own_", id)] = 1;
        playerVariables[Var("ft_new_", id)] = 0;
        ship->AddSystem(id);
        if (!Owns(ship, id))
        {
            hs_log_file("LayoutReload: WARNING could not install system %d\n", id);
            playerVariables[Var("ft_own_", id)] = 0;
            playerVariables[Var("ft_new_", id)] = 1;
        }
    }
    G_->GetWorld()->commandGui->sysControl.CreateSystemBoxes();
}

static void ApplyDesign()
{
    if (!design.InBounds(cols, rows) || !design.PilotRightmost(loadedDesign))
    {
        Refuse("Can't apply: a room is outside the hangar or right of the pilot. Use Reset Ship.");
        return;
    }
    int airlocks = OriginalLayout(LayoutName(PlayerBlueprint())).Airlocks();
    if (design.Airlocks() < airlocks)
    {
        std::ostringstream why;
        why << "Can't apply: this ship needs at least " << airlocks << " airlocks (doors to space).";
        Refuse(why.str());
        return;
    }
    std::vector<std::pair<int, int>> halves;
    Layout next = design.Expand(halves);
    const std::pair<int, int>& hull = G_->GetWorld()->playerShip->shipManager->ship.hullIntegrity;
    if (next.MaxHull() <= hull.second - hull.first)
    {
        Refuse("Can't apply: your ship is too damaged to be made that small. Repair first.");
        return;
    }
    for (const LRoom& r : design.rooms)
    {
        if (design.rooms.size() > 1 && !design.Touches(r.key))
        {
            Refuse("Can't apply: a room is floating in space (outlined in red).");
            return;
        }
        if (!design.RoomHasDoor(r.key))
        {
            Refuse("Can't apply: every room needs a door (see the red outline).");
            return;
        }
    }
    if (!design.Connected())
    {
        Refuse("Can't apply: every room must be reachable through doors.");
        return;
    }
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    // Only installing new systems doesn't need the ship rebuilt, so the beacon stays
    bool rebuild = !SameShip(currentFile, next, loadedDesign.systems);
    if (rebuild && !SafeToReload(ship))
    {
        Refuse("Can't apply now: battery running, intruders aboard, or crew dying/cloning.");
        return;
    }
    std::vector<int> placed;
    for (int id : waiting) if (design.systems.count(id)) placed.push_back(id);
    int cost = Price(design);
    if (cost > ship->currentScrap)
    {
        Refuse("Not enough scrap for these changes.");
        return;
    }
    if (!rebuild) NumberLike(next, halves, currentFile);
    SlotMap spots = MapSlots(currentFile, loadedDesign, design, next);
    Layout full = next;
    AddReservedRooms(full);
    Layout saved = full.ForSaving(openX, openY);
    const std::string name = ship->myBlueprint.blueprintName;
    FileBackup oldLayout = BackUp(LayoutPath(name)), oldSystems = BackUp(SystemsPath(name));
    if (!WriteText(LayoutPath(name), saved.LayoutText()) || !WriteText(SystemsPath(name), saved.SystemsText(halves, DesignSignature(PlayerBlueprint()))))
    {
        PutBack(name, oldLayout, oldSystems);
        Refuse("Could not save the design files.");
        return;
    }
    editorOpen = false;
    ship->currentScrap -= cost; // the rebuild carries scrap over
    if (!rebuild)
    {
        blueprintDesigns[name].loaded = false; // read the files again
        InstallPlaced(placed);
        Banner(placed.empty() ? "NO CHANGES" : "SYSTEM INSTALLED");
        HangarSound(placed.empty() ? "moreInfoOff" : "teleport");
    }
    else if (!RebuildShip(spots))
    {
        ship->currentScrap += cost;
        PutBack(name, oldLayout, oldSystems);
    }
    else
    {
        InstallPlaced(placed);
        Banner("REFIT COMPLETE");
        HangarSound("levelup");
    }
}

// Reset brings back sold rooms, so their price has to be paid back (or selling would be free scrap)
static int ResetPrice()
{
    ShipBlueprint* bp = PlayerBlueprint();
    if (!bp) return 0;
    int price = OriginalLayout(LayoutName(bp)).RoomValue() - loadedDesign.RoomValue();
    return price > 0 ? price : 0;
}

static void ResetDesign()
{
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    if (!SafeToReload(ship))
    {
        Refuse("Can't reset now: battery running, intruders aboard, or crew dying/cloning.");
        return;
    }
    ShipBlueprint* bp = PlayerBlueprint();
    if (!bp) return;
    Layout original = OriginalLayout(LayoutName(bp));
    BlueprintDesign& d = blueprintDesigns[bp->blueprintName];
    for (auto& entry : bp->systemInfo) original.systems[entry.first] = d.originalsStored ? d.original[entry.first] : entry.second.location;
    const std::pair<int, int>& hull = ship->ship.hullIntegrity;
    if (original.MaxHull() <= hull.second - hull.first)
    {
        Refuse("Can't reset: your ship is too damaged. Repair first.");
        return;
    }
    int price = ResetPrice();
    if (price > ship->currentScrap)
    {
        std::ostringstream why;
        why << "Reset needs " << price << " scrap to buy back the rooms you sold.";
        Refuse(why.str());
        return;
    }
    SlotMap same; // crew keep their room number where it still exists
    for (const LRoom& r : currentFile.rooms)
    {
        for (int slot = 0; slot < r.w * r.h; ++slot) same[std::make_pair(r.key, slot)] = std::make_pair(r.key, slot);
    }
    const std::string name = bp->blueprintName;
    FileBackup oldLayout = BackUp(LayoutPath(name)), oldSystems = BackUp(SystemsPath(name));
    std::remove(LayoutPath(name).c_str());
    std::remove(SystemsPath(name).c_str());
    ship->currentScrap -= price;
    if (!RebuildShip(same))
    {
        ship->currentScrap += price;
        PutBack(name, oldLayout, oldSystems);
        editorOpen = false;
        return;
    }
    OpenEditor();
    message = "Ship restored to its original layout.";
    flashes.push_back({GRID_X, GRID_Y, cols * TILE, rows * TILE, 0.4f, 0.9f, 1.f, Now()});
    HangarSound("downgradeSystem");
}

// Which wall is the mouse next to?
static bool WallAt(Point mouse, int& dx, int& dy, int& vertical)
{
    float gx = (mouse.x - GRID_X) / (float)TILE;
    float gy = (mouse.y - GRID_Y) / (float)TILE;
    float distVertical = std::fabs(gx - std::floor(gx + 0.5f));
    float distHorizontal = std::fabs(gy - std::floor(gy + 0.5f));
    vertical = distVertical < distHorizontal ? 1 : 0;
    if ((vertical ? distVertical : distHorizontal) > 0.28f) return false;
    dx = (int)std::floor(vertical ? gx + 0.5f : gx);
    dy = (int)std::floor(vertical ? gy : gy + 0.5f);
    return dx >= 0 && dy >= 0 && dx <= cols && dy <= rows;
}

// Which half of a room the mouse is over, for a room holding (or about to hold) this system
static int HalfAt(const Layout& layout, const LRoom& r, Point mouse, int id)
{
    float offset = layout.SideBySide(r.key, id) ? (mouse.x - GRID_X) / (float)TILE - r.x : (mouse.y - GRID_Y) / (float)TILE - r.y;
    return offset >= 1.f ? 1 : 0;
}

static void ClickSystems(Point mouse, int room)
{
    const LRoom* r = design.Lookup(room);
    if (!r) return;
    if (room == design.PilotRoom())
    {
        Refuse("Piloting can't be moved or share its room.");
    }
    else if (heldNew != -1)
    {
        if (!design.CanHold(room, heldNew))
        {
            Refuse(design.HasSystem(room) ? "There's no space for it in that room." : "That system needs a different size of room.");
            return;
        }
        design.PutSystem(heldNew, -1, room, HalfAt(design, *r, mouse, heldNew));
        heldNew = -1;
        message = "Placed. Press Apply to install it.";
    }
    else if (heldSystem == -1)
    {
        int id = design.SystemAt(room, HalfAt(design, *r, mouse, -1));
        if (id == -1) return;
        heldSystem = id;
        heldFrom = room;
        message = design.Small(id) ? "Click a room. Two of these can share a 2x2 room." : "Now click a room of the same size.";
        HangarSound("moreInfoOn");
    }
    else if (design.MoveSystem(heldSystem, heldFrom, room, HalfAt(design, *r, mouse, heldSystem)))
    {
        heldSystem = -1;
        message = "System moved.";
    }
    else Refuse("It doesn't fit there. Right-click to put it down.");
}

static void ClickGrid(Point mouse)
{
    float gx = (mouse.x - GRID_X) / (float)TILE;
    float gy = (mouse.y - GRID_Y) / (float)TILE;
    int x = (int)std::floor(gx);
    int y = (int)std::floor(gy);

    if (tool == TOOL_DOORS)
    {
        int dx, dy, vertical;
        if (WallAt(mouse, dx, dy, vertical)) design.ToggleDoor(dx, dy, vertical);
        return;
    }

    if (x < 0 || y < 0 || x >= cols || y >= rows) return;
    int room = design.RoomAt(x, y);

    switch (tool)
    {
    case TOOL_MOVE:
        if (held == -1) held = room;
        else
        {
            Layout next = design;
            if (!next.Move(held, x, y, cols, rows)) Refuse("It doesn't fit there. Right-click to put it down.");
            else if (!next.Touches(held)) Refuse("Rooms must be placed next to another room.");
            else if (!next.PilotRightmost(loadedDesign)) Refuse("The pilot room must stay the rightmost room.");
            else { design = next; held = -1; message = "Room moved. Check its doors."; }
        }
        break;
    case TOOL_ADD:
    {
        Layout next = design;
        if (!next.Add(x, y, roomShapes[addShape].w, roomShapes[addShape].h, cols, rows)) Refuse("It doesn't fit there.");
        else if (!next.Touches(next.rooms.back().key)) Refuse("Rooms must be placed next to another room.");
        else if (!next.PilotRightmost(loadedDesign)) Refuse("The pilot room must stay the rightmost room.");
        else { design = next; message = "Room added. Give it a door."; }
        break;
    }
    case TOOL_SELL:
        if (room == -1) break;
        if (room == design.PilotRoom()) Refuse("The pilot room can't be sold.");
        else if (design.HasSystem(room)) Refuse("That room has a system. Move the system out first.");
        else if (design.Delete(room)) message = "Room sold. The scrap changes hands when you press Apply.";
        break;
    case TOOL_SYSTEMS:
        if (room != -1) ClickSystems(mouse, room);
        break;
    default:
        break;
    }
}

static void RoomFlash(const LRoom& r, float red, float green, float blue)
{
    flashes.push_back({GRID_X + r.x * TILE, GRID_Y + r.y * TILE, r.w * TILE, r.h * TILE, red, green, blue, Now()});
}

static void DoorFlash(const LDoor& d, float red, float green, float blue)
{
    int x = GRID_X + d.x * TILE, y = GRID_Y + d.y * TILE;
    if (d.vertical) flashes.push_back({x - 5, y + 5, 10, TILE - 10, red, green, blue, Now()});
    else flashes.push_back({x + 5, y - 5, TILE - 10, 10, red, green, blue, Now()});
}

static std::set<int> SystemsIn(const Layout& layout, int key)
{
    std::set<int> result;
    for (const auto& s : layout.systems) for (int room : s.second) if (room == key) result.insert(s.first);
    return result;
}

// Same systems, in the same halves?
static bool SameContents(const Layout& a, const Layout& b, int key)
{
    std::set<int> ids = SystemsIn(a, key);
    if (ids != SystemsIn(b, key)) return false;
    for (int id : ids) if (a.lower.count(id) != b.lower.count(id)) return false;
    return true;
}

static bool HasDoor(const Layout& layout, const LDoor& d)
{
    for (const LDoor& o : layout.doors) if (o.x == d.x && o.y == d.y && o.vertical == d.vertical) return true;
    return false;
}

static void ShowChanges(const Layout& before, Point mouse)
{
    for (const LRoom& r : design.rooms)
    {
        const LRoom* old = before.Lookup(r.key);
        if (!old || old->x != r.x || old->y != r.y) RoomFlash(r, 0.6f, 1.f, 0.6f);
        else if (!SameContents(before, design, r.key)) RoomFlash(r, 0.4f, 0.9f, 1.f);
    }
    for (const LRoom& r : before.rooms)
    {
        if (!design.Lookup(r.key)) RoomFlash(r, 1.f, 0.3f, 0.25f);
    }
    for (const LDoor& d : design.doors) if (!HasDoor(before, d)) DoorFlash(d, 1.f, 0.75f, 0.2f);
    for (const LDoor& d : before.doors) if (!HasDoor(design, d)) DoorFlash(d, 1.f, 0.3f, 0.25f);

    int change = Price(design) - Price(before);
    if (change != 0)
    {
        std::ostringstream out;
        out << (change > 0 ? "-" : "+") << (change > 0 ? change : -change) << " scrap";
        if (change > 0) popups.push_back({mouse.x, mouse.y - 20, out.str(), 1.f, 0.9f, 0.37f, Now()});
        else popups.push_back({mouse.x, mouse.y - 20, out.str(), 0.5f, 1.f, 0.5f, Now()});
    }
}

// ---- System shop ----

enum ShopState { SHOP_OWNED, SHOP_WAITING, SHOP_FOR_SALE };
struct ShopRow { int id; ShopState state; int price; };

// Engines, oxygen, weapons and piloting can never be sold. Artillery has its own rules.
static bool Tradeable(int id) { return id != 1 && id != 2 && id != 3 && id != 6 && id != 11; }

// What a sale pays, as a share of the value. Captain's Edition's Cargo Teleporter makes it 70.
static int SellPercent()
{
    return G_->GetWorld()->playerShip->shipManager->HasAugmentation("AE_TRADE_BOOSTER") ? 70 : 50;
}

static int AugmentSlots(ShipManager* ship)
{
    int slots = CustomShipSelect::GetInstance()->GetDefinition(ship->myBlueprint.blueprintName).augSlots;
    if (ship->HasAugmentation("AUGMENT_SLOT")) slots += (int)ship->GetAugmentationValue("AUGMENT_SLOT");
    return slots;
}

// Percent off new systems, set by the rescued space station event
static int Discount()
{
    auto it = playerVariables.find("ft_discount");
    return it != playerVariables.end() && it->second > 0 && it->second < 100 ? it->second : 0;
}

static std::vector<ShopRow> ShopRows()
{
    std::vector<ShopRow> result;
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    ShipBlueprint* bp = PlayerBlueprint();
    if (!bp) return result;
    for (auto& entry : bp->systemInfo)
    {
        int id = entry.first;
        if (!Tradeable(id) || entry.second.location.empty()) continue;
        SystemBlueprint* sysBp = G_->GetBlueprints()->GetSystemBlueprint(ShipSystem::SystemIdToName(id));
        if (!sysBp || sysBp->desc.cost <= 0) continue;

        ShopRow row = {id, SHOP_FOR_SALE, sysBp->desc.cost * (100 - Discount()) / 100};
        if (IsWaiting(id))
        {
            row.state = SHOP_WAITING;
            row.price = sysBp->desc.cost * SellPercent() / 100;
        }
        else if (Owns(ship, id))
        {
            // Half of what it cost, plus half of the upgrades bought since
            auto own = ship->myBlueprint.systemInfo.find(id);
            int level = own != ship->myBlueprint.systemInfo.end() && own->second.powerLevel > 0 ? own->second.powerLevel : sysBp->startPower;
            int current = level;
            for (ShipSystem* sys : ship->vSystemList) if (sys->GetId() == id) current = sys->powerState.second;
            int value = sysBp->desc.cost;
            for (int from = level; from < current; ++from)
            {
                if (from >= 1 && from - 1 < (int)sysBp->upgradeCosts.size()) value += sysBp->upgradeCosts[from - 1];
            }
            row.state = SHOP_OWNED;
            row.price = value * SellPercent() / 100;
        }
        result.push_back(row);
    }
    return result;
}

static void SellSystem(const ShopRow& row)
{
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    if (row.state == SHOP_OWNED)
    {
        if (!SafeToReload(ship))
        {
            Refuse("Can't sell now: battery running, intruders aboard, or crew dying/cloning.");
            return;
        }
        playerVariables[Var("ft_own_", row.id)] = 0;
        ship->RemoveSystem(row.id);
        if (Owns(ship, row.id))
        {
            playerVariables[Var("ft_own_", row.id)] = 1;
            Refuse("The game wouldn't remove that system.");
            return;
        }
    }
    playerVariables[Var("ft_new_", row.id)] = 0;
    ship->currentScrap += row.price;

    // The room stays, empty
    auto was = loadedDesign.systems.find(row.id);
    if (was != loadedDesign.systems.end()) reservedRooms[row.id] = was->second;
    loadedDesign.systems.erase(row.id);
    design.systems.erase(row.id);
    design.lower.erase(row.id);
    for (size_t i = waiting.size(); i-- > 0;) if (waiting[i] == row.id) waiting.erase(waiting.begin() + i);
    held = -1;
    heldNew = -1;
    heldSystem = -1;
    message = "Sold.";
}

static void BuySystem(const ShopRow& row)
{
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    if ((row.id == 5 && IsWaiting(13)) || (row.id == 13 && IsWaiting(5)) || ship->SystemWillReplace(row.id) != -1)
    {
        Refuse("Sell your other medical system first.");
        return;
    }
    if (row.price > ship->currentScrap)
    {
        Refuse("Not enough scrap for that system.");
        return;
    }
    if (!UnderSystemLimit(ship, row.id))
    {
        Refuse("Your ship can't hold any more of those.");
        return;
    }
    ship->currentScrap -= row.price;
    playerVariables[Var("ft_own_", row.id)] = 0;
    playerVariables[Var("ft_new_", row.id)] = 1;
    waiting.push_back(row.id);
    tool = TOOL_SYSTEMS;
    held = -1;
    heldSystem = -1;
    heldNew = row.id;
    message = "Bought. Click an empty room for it, then press Apply.";
}

// The systems on the open shop page: for sale, or ones the player has
static std::vector<ShopRow> PageRows()
{
    std::vector<ShopRow> result;
    for (const ShopRow& row : ShopRows())
    {
        if ((row.state != SHOP_FOR_SALE) == SellPage()) result.push_back(row);
    }
    return result;
}

// ---- Augment shop ----

struct AugRow { std::string name, title; int price; };

// Store augments only. Race and ship ones (rarity 0), trade goods and hidden ones stay out.
static bool AugmentTradeable(const std::string& name, const AugmentBlueprint& bp)
{
    return bp.desc.cost > 0 && bp.desc.rarity > 0 && name.compare(0, 3, "TE_") != 0 && name.compare(0, 6, "HIDDEN") != 0;
}

static std::string AugmentTitle(const std::string& name, AugmentBlueprint& bp)
{
    std::string title = bp.desc.title.GetText();
    return title.empty() ? name : title;
}

static std::vector<AugRow> AugmentRows(bool selling)
{
    std::vector<AugRow> result;
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    std::map<std::string, AugmentBlueprint>& all = G_->GetBlueprints()->augmentBlueprints;
    if (selling)
    {
        std::set<std::string> seen;
        for (const std::string& name : ship->GetAugmentationList())
        {
            auto it = all.find(name);
            if (it == all.end() || !AugmentTradeable(name, it->second) || !seen.insert(name).second) continue;
            result.push_back({name, AugmentTitle(name, it->second), it->second.desc.cost * SellPercent() / 100});
        }
    }
    else
    {
        for (auto& entry : all)
        {
            if (!AugmentTradeable(entry.first, entry.second)) continue;
            if (ship->HasAugmentation(entry.first) > 0 && !entry.second.stacking) continue; // already have it
            result.push_back({entry.first, AugmentTitle(entry.first, entry.second), entry.second.desc.cost * (100 - Discount()) / 100});
        }
    }
    std::sort(result.begin(), result.end(), [](const AugRow& a, const AugRow& b) { return a.title < b.title; });
    return result;
}

static void BuyAugment(const AugRow& row)
{
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    if (row.price > ship->currentScrap) { Refuse("Not enough scrap for that augment."); return; }
    int count = ship->GetAugmentationCount();
    if (count >= AugmentSlots(ship)) { Refuse("No free augment slot. Sell one first."); return; }
    ship->AddAugmentation(row.name);
    if (ship->GetAugmentationCount() <= count) { Refuse("The ship wouldn't take that augment."); return; }
    ship->currentScrap -= row.price;
    message = "Augment installed.";
}

static void SellAugment(const AugRow& row)
{
    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    int had = ship->HasAugmentation(row.name);
    ship->RemoveAugmentation(row.name);
    if (ship->HasAugmentation(row.name) >= had) { Refuse("The game wouldn't remove that augment."); return; }
    ship->currentScrap += row.price;
    message = "Augment sold.";
}

static int CardX(int i) { return CARD_X + (i % 3) * CARD_STEP_X; }
static int CardY(int i) { return CARD_Y + (i / 3) * CARD_STEP_Y; }

static int AugmentPages(size_t count) { return count ? ((int)count + PAGE_SIZE - 1) / PAGE_SIZE : 1; }

static bool ClickAugments(Point mouse)
{
    std::vector<AugRow> list = AugmentRows(SellPage());
    int pages = AugmentPages(list.size());
    if (augPage >= pages) augPage = pages - 1;
    if (pages > 1)
    {
        if (Inside(mouse, PREV_X, PAGER_Y, PAGER_W, BUTTON_H)) { augPage = (augPage + pages - 1) % pages; HangarSound("moreInfoOn"); return true; }
        if (Inside(mouse, NEXT_X, PAGER_Y, PAGER_W, BUTTON_H)) { augPage = (augPage + 1) % pages; HangarSound("moreInfoOn"); return true; }
    }
    for (int j = 0; j < PAGE_SIZE; ++j)
    {
        size_t i = augPage * PAGE_SIZE + j;
        if (i >= list.size()) break;
        if (!Inside(mouse, CardX(j), CardY(j), CARD_W, CARD_H)) continue;
        refused = false;
        if (!SellPage()) BuyAugment(list[i]);
        else if (confirmAug == list[i].name) SellAugment(list[i]);
        else
        {
            confirmAug = list[i].name;
            message = "Click again to sell it. Cancel will not undo a sale.";
            HangarSound("hoverBeep");
            return true;
        }
        confirmAug.clear();
        if (!refused)
        {
            popups.push_back({mouse.x + 40, mouse.y - 10, SellPage() ? "SOLD" : "BOUGHT", 1.f, 0.9f, 0.37f, Now()});
            Burst(mouse.x, mouse.y, 30, 1.f, 0.9f, 0.37f);
            HangarSound(SellPage() ? "sell" : "buy");
        }
        return true;
    }
    confirmAug.clear();
    return false;
}

static bool ClickShop(Point mouse)
{
    if (AugmentPage()) return ClickAugments(mouse);
    std::vector<ShopRow> list = PageRows();
    for (size_t i = 0; i < list.size(); ++i)
    {
        if (!Inside(mouse, CardX(i), CardY(i), CARD_W, CARD_H)) continue;
        refused = false;
        if (list[i].state == SHOP_FOR_SALE) BuySystem(list[i]);
        else if (confirmSell == list[i].id) SellSystem(list[i]);
        else
        {
            confirmSell = list[i].id;
            message = "Click again to sell it. Cancel will not undo a sale.";
            HangarSound("hoverBeep");
            return true;
        }
        confirmSell = -1;
        if (!refused)
        {
            popups.push_back({mouse.x + 40, mouse.y - 10, list[i].state == SHOP_FOR_SALE ? "BOUGHT" : "SOLD", 1.f, 0.9f, 0.37f, Now()});
            Burst(mouse.x, mouse.y, 30, 1.f, 0.9f, 0.37f);
            HangarSound(list[i].state == SHOP_FOR_SALE ? "buy" : "sell");
        }
        return true;
    }
    confirmSell = -1;
    return false;
}

static void ClickEffects(const Layout& before, int heldBefore)
{
    bool moved = false, systemsChanged = false;
    for (const LRoom& r : design.rooms)
    {
        const LRoom* old = before.Lookup(r.key);
        int x = GRID_X + r.x * TILE, y = GRID_Y + r.y * TILE, w = r.w * TILE, h = r.h * TILE;
        if (!old || old->x != r.x || old->y != r.y)
        {
            moved = true;
            for (int i = 0; i <= 4; ++i) // weld the room into place
            {
                Burst(x + w * i / 4, y, 5, 1.f, 0.8f, 0.3f);
                Burst(x + w * i / 4, y + h, 5, 1.f, 0.8f, 0.3f);
            }
        }
        else if (!SameContents(before, design, r.key))
        {
            systemsChanged = true;
            Burst(x + w / 2, y + h / 2, 30, 0.4f, 0.9f, 1.f, 120.f, -60.f); // rising blue motes
        }
    }
    for (const LRoom& r : before.rooms)
    {
        if (design.Lookup(r.key)) continue;
        for (int i = 0; i < 6; ++i) // falling debris
        {
            Burst(GRID_X + r.x * TILE + std::rand() % (r.w * TILE), GRID_Y + r.y * TILE + std::rand() % (r.h * TILE),
                  7, 0.75f, 0.73f, 0.7f, 110.f, 500.f);
        }
    }
    int doorsAdded = 0, doorsRemoved = 0;
    for (const LDoor& d : design.doors)
    {
        if (HasDoor(before, d)) continue;
        ++doorsAdded;
        Burst(GRID_X + d.x * TILE + (d.vertical ? 0 : TILE / 2), GRID_Y + d.y * TILE + (d.vertical ? TILE / 2 : 0), 14, 1.f, 0.6f, 0.2f);
    }
    for (const LDoor& d : before.doors) if (!HasDoor(design, d)) ++doorsRemoved;

    if (design.rooms.size() < before.rooms.size()) HangarSound("sell");
    else if (moved) HangarSound("upgradeSystem");
    else if (systemsChanged) HangarSound("teleport");
    else if (doorsAdded) HangarSound("powerUpSystem");
    else if (doorsRemoved) HangarSound("powerDownSystem");
    else if (held != heldBefore && held != -1) HangarSound("moreInfoOn");
}

static void SelectTool(int next)
{
    tool = next;
    held = -1;
    heldNew = -1;
    heldSystem = -1;
    confirmSell = -1;
    confirmAug.clear();
    HangarSound("moreInfoOn");
    if (tool == TOOL_MOVE) message = "Click a room to pick it up, then click where its top-left corner goes.";
    else if (tool == TOOL_ADD) message = "Pick a room size, then click where its top-left corner goes.";
    else if (tool == TOOL_SELL) message = "Click an empty room to sell it.";
    else if (tool == TOOL_DOORS) message = "Click a wall to add or remove a door.";
    else if (tool == TOOL_SYSTEMS) message = "Click a system, then the room it should go to.";
    else if (shopPage == 0) message = "Click a system to buy it. You choose its room afterwards.";
    else if (shopPage == 1) message = "Click a system twice to sell it. Engines, piloting, weapons and oxygen can't be sold.";
    else if (shopPage == 2) message = "Click an augment to buy it.";
    else message = "Click an augment twice to sell it.";
}

static const int PAY_X = 420, LEAVE_X = 660, REPAIR_Y = 446, REPAIR_W = 200;

static void ClickRepair(Point mouse)
{
    if (Inside(mouse, LEAVE_X, REPAIR_Y, REPAIR_W, BUTTON_H))
    {
        editorOpen = repairOpen = false;
        HangarSound("moreInfoOff");
    }
    else if (Inside(mouse, PAY_X, REPAIR_Y, REPAIR_W, BUTTON_H))
    {
        ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
        int cost = RepairCost();
        if (cost > ship->currentScrap)
        {
            Refuse("Not enough scrap for the repairs.");
            return;
        }
        ship->currentScrap -= cost;
        KeepDamage(ship, 0);
        OpenEditor();
        message = "Hull repaired. Click a room to pick it up.";
        Burst(mouse.x, mouse.y, 30, 0.5f, 1.f, 0.5f);
        HangarSound("buy");
    }
}

static void ClickEditor(Point mouse)
{
    if (repairOpen)
    {
        ClickRepair(mouse);
        return;
    }
    if (tool == TOOL_SHOP && ClickShop(mouse)) return;
    confirmSell = -1;
    for (size_t i = 0; i < waiting.size(); ++i)
    {
        if (!Inside(mouse, TRAY_X + 10, TRAY_Y + 40 + (int)i * TRAY_STEP, TRAY_W - 20, BUTTON_H)) continue;
        int id = waiting[i];
        design.systems.erase(id); // picking it again takes it back out of its room
        design.lower.erase(id);
        tool = TOOL_SYSTEMS;
        held = -1;
        heldSystem = -1;
        heldNew = id;
        message = design.Small(id) ? "Click a room for it. It can take half of a 2x2 room." : "Click an empty room of the right size for it.";
        HangarSound("moreInfoOn");
        return;
    }
    for (int i = 0; i < TOOL_COUNT; ++i)
    {
        if (Inside(mouse, TOOL_X + i * TOOL_STEP, TOOL_Y, TOOL_W, BUTTON_H))
        {
            SelectTool(i);
            return;
        }
    }
    if (tool == TOOL_ADD)
    {
        for (int i = 0; i < SHAPE_COUNT; ++i)
        {
            if (!Inside(mouse, SHAPE_X + i * SHAPE_STEP, SUB_Y, SHAPE_W, BUTTON_H)) continue;
            addShape = i;
            message = "Click where the new room's top-left corner goes.";
            HangarSound("moreInfoOn");
            return;
        }
    }
    if (tool == TOOL_SHOP)
    {
        for (int i = 0; i < 4; ++i)
        {
            if (!Inside(mouse, TAB_X + i * TAB_STEP, SUB_Y, TAB_W, BUTTON_H)) continue;
            shopPage = i;
            augPage = 0;
            SelectTool(TOOL_SHOP);
            return;
        }
    }

    if (Inside(mouse, APPLY_X, BOTTOM_Y, BOTTOM_W, BUTTON_H)) ApplyDesign();
    else if (Inside(mouse, CANCEL_X, BOTTOM_Y, BOTTOM_W, BUTTON_H))
    {
        editorOpen = false;
        HangarSound("moreInfoOff");
    }
    else if (Inside(mouse, RESET_X, BOTTOM_Y, BOTTOM_W, BUTTON_H)) ResetDesign();
    else if (tool != TOOL_SHOP) // the shop page covers the grid
    {
        Layout before = design;
        int heldBefore = held;
        refused = false;
        ClickGrid(mouse);
        if (!refused)
        {
            ShowChanges(before, mouse);
            ClickEffects(before, heldBefore);
        }
        else flashes.push_back({mouse.x - 14, mouse.y - 14, 28, 28, 1.f, 0.25f, 0.2f, Now()});
    }
}

static void Box(int x, int y, int w, int h, float r, float g, float b, float a = 1.f)
{
    CSurface::GL_DrawRect(x, y, w, h, GL_Color(r, g, b, a));
}

static void Outline(int x, int y, int w, int h, int line, float r, float g, float b, float a = 1.f)
{
    Box(x, y, w, line, r, g, b, a);
    Box(x, y + h - line, w, line, r, g, b, a);
    Box(x, y + line, line, h - 2 * line, r, g, b, a);
    Box(x + w - line, y + line, line, h - 2 * line, r, g, b, a);
}

// A box with its corners clipped, like the game's buttons and windows
static void Clipped(int x, int y, int w, int h, float r, float g, float b, float a = 1.f)
{
    Box(x + 4, y, w - 8, 4, r, g, b, a);
    Box(x, y + 4, w, h - 8, r, g, b, a);
    Box(x + 4, y + h - 4, w - 8, 4, r, g, b, a);
}

static void Panel(int x, int y, int w, int h)
{
    Clipped(x, y, w, h, 0.85f, 0.9f, 0.88f);                    // light border
    Clipped(x + 3, y + 3, w - 6, h - 6, 0.13f, 0.18f, 0.2f, 1.f); // dark inside
}

static void Text(int font, int x, int y, const std::string& text, float r, float g, float b, float a = 1.f)
{
    CSurface::GL_SetColor(GL_Color(r, g, b, a));
    freetype::easy_printCenter(font, x, y, text);
}

static void DrawButton(int x, int y, int w, const std::string& label, bool selected)
{
    bool hover = Inside(G_->GetMouseControl()->position, x, y, w, BUTTON_H);
    if (hover) hoveredButton = x * 10000 + y;
    if (selected) Box(x + 8, y + BUTTON_H + 5, w - 16, 2, 1.f, 0.9f, 0.37f, 0.6f + 0.4f * std::sin((Now() % 1200) * 0.005236f));
    if (hover) Clipped(x - 2, y - 2, w + 4, BUTTON_H + 4, 1.f, 0.9f, 0.37f, 0.45f); // glow
    Clipped(x, y + 3, w, BUTTON_H, 0.f, 0.f, 0.f, 0.45f);
    if (hover || selected) Clipped(x, y, w, BUTTON_H, 1.f, 0.9f, 0.37f);
    else Clipped(x, y, w, BUTTON_H, 0.92f, 0.96f, 0.9f);
    Text(10, x + w / 2, y + 8, label, 0.13f, 0.18f, 0.2f);
}

// The game's own room icon for a system, faded if the ship doesn't own it yet
static bool DrawSystemIcon(int systemId, int x, int y, int size, bool installed)
{
    std::string path = "icons/s_" + ShipSystem::SystemIdToName(systemId) + "_overlay.png";
    if (!G_->GetResources()->ImageExists(path)) return false;
    GL_Texture* tex = G_->GetResources()->GetImageId(path);
    if (!tex) return false;
    CSurface::GL_BlitImage(tex, x - size / 2, y - size / 2, size, size, 0.f, GL_Color(1.f, 1.f, 1.f, installed ? 1.f : 0.35f), false);
    return true;
}

static void DrawRoom(const LRoom& r)
{
    int x = GRID_X + r.x * TILE, y = GRID_Y + r.y * TILE, w = r.w * TILE, h = r.h * TILE;
    Box(x + 4, y + 4, w, h, 0.f, 0.f, 0.f, 0.35f);              // shadow
    Box(x, y, w, h, 0.f, 0.f, 0.f);                             // wall
    Box(x + 2, y + 2, w - 4, h - 4, 0.9f, 0.89f, 0.86f);        // floor
    for (int i = 1; i < r.w; ++i) Box(x + i * TILE, y + 2, 1, h - 4, 0.72f, 0.7f, 0.68f);
    for (int i = 1; i < r.h; ++i) Box(x + 2, y + i * TILE, w - 4, 1, 0.72f, 0.7f, 0.68f);

    if (r.key == design.PilotRoom()) Outline(x + 3, y + 3, w - 6, h - 6, 2, 0.95f, 0.75f, 0.2f);
    if (r.key == held)
    {
        float pulse = 0.35f + 0.25f * std::sin((Now() % 1000) * 0.006283f);
        Box(x + 2, y + 2, w - 4, h - 4, 1.f, 0.9f, 0.37f, pulse);
    }

    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    bool shared = design.Shared(r.key);
    bool side = shared && design.SideBySide(r.key);
    if (shared) // dashed line between the two halves
    {
        for (int i = 4; i + 4 <= (side ? h : w) - 2; i += 8)
        {
            if (side) Box(x + w / 2 - 1, y + i, 2, 4, 0.45f, 0.43f, 0.4f);
            else Box(x + i, y + h / 2 - 1, 4, 2, 0.45f, 0.43f, 0.4f);
        }
    }

    std::set<int> inside = SystemsIn(design, r.key);
    std::vector<int> ids(inside.begin(), inside.end());
    int count = shared ? 2 : ids.size();
    for (int i = 0; i < count; ++i)
    {
        int id = shared ? design.SystemAt(r.key, i) : ids[i];
        if (id == -1) continue;
        // the part of the room this system gets
        int px = x, py = y, pw = w, ph = h;
        if (shared && side) { px = x + i * w / 2; pw = w / 2; }
        else if (shared) { py = y + i * h / 2; ph = h / 2; }
        else { px = x + i * w / count; pw = w / count; }
        if (id == heldSystem && r.key == heldFrom)
        {
            float pulse = 0.35f + 0.25f * std::sin((Now() % 1000) * 0.006283f);
            Box(px + 2, py + 2, pw - 4, ph - 4, 1.f, 0.9f, 0.37f, pulse);
        }
        int size = TILE - 4;
        if (pw - 2 < size) size = pw - 2;
        if (ph - 2 < size) size = ph - 2;
        if (!DrawSystemIcon(id, px + pw / 2, py + ph / 2, size, Owns(ship, id)))
        {
            Text(6, px + pw / 2, py + ph / 2 - 5, ShipSystem::SystemIdToName(id), 0.1f, 0.1f, 0.1f);
        }
    }
}

static void DrawDoor(const LDoor& d, float r, float g, float b, float a)
{
    int x = GRID_X + d.x * TILE, y = GRID_Y + d.y * TILE;
    int length = TILE * 3 / 5, start = (TILE - length) / 2;
    int dx = d.vertical ? x - 4 : x + start, dy = d.vertical ? y + start : y - 4;
    int w = d.vertical ? 8 : length, h = d.vertical ? length : 8;
    Box(dx, dy, w, h, 0.f, 0.f, 0.f, a);
    Box(dx + 2, dy + 2, w - 4, h - 4, r, g, b, a);
    if (d.vertical) Box(dx + 2, dy + h / 2, w - 4, 1, 0.f, 0.f, 0.f, a); // the split between the two halves
    else Box(dx + w / 2, dy + 2, 1, h - 4, 0.f, 0.f, 0.f, a);
}

static void Footprint(int x, int y, int w, int h, bool good)
{
    float r = good ? 0.4f : 1.f, g = good ? 1.f : 0.3f, b = good ? 0.4f : 0.25f;
    Box(GRID_X + x * TILE, GRID_Y + y * TILE, w * TILE, h * TILE, r, g, b, 0.35f);
    Outline(GRID_X + x * TILE, GRID_Y + y * TILE, w * TILE, h * TILE, 2, r, g, b, 0.9f);
}

// What would happen if the player clicked here
static void DrawPreview(Point mouse)
{
    if (tool == TOOL_DOORS)
    {
        LDoor d;
        if (!WallAt(mouse, d.x, d.y, d.vertical)) return;
        if (HasDoor(design, d)) DrawDoor(d, 1.f, 0.25f, 0.2f, 0.9f);
        else
        {
            int a, b;
            design.Sides(d, a, b);
            if (a != b) DrawDoor(d, 0.4f, 1.f, 0.4f, 0.75f);
        }
        return;
    }

    if (!Inside(mouse, GRID_X, GRID_Y, cols * TILE, rows * TILE)) return;
    int x = (mouse.x - GRID_X) / TILE, y = (mouse.y - GRID_Y) / TILE;
    const LRoom* over = design.Lookup(design.RoomAt(x, y));

    if (tool == TOOL_ADD)
    {
        int w = roomShapes[addShape].w, h = roomShapes[addShape].h;
        Layout next = design;
        Footprint(x, y, w, h, next.Add(x, y, w, h, cols, rows) && next.Touches(next.rooms.back().key) && next.PilotRightmost(loadedDesign));
    }
    else if (tool == TOOL_MOVE && held != -1)
    {
        const LRoom* room = design.Lookup(held);
        if (!room) return;
        Layout next = design;
        Footprint(x, y, room->w, room->h, next.Move(held, x, y, cols, rows) && next.Touches(held) && next.PilotRightmost(loadedDesign));
    }
    else if (over)
    {
        int rx = GRID_X + over->x * TILE, ry = GRID_Y + over->y * TILE, rw = over->w * TILE, rh = over->h * TILE;
        if (tool == TOOL_SELL)
        {
            if (!design.HasSystem(over->key) && over->key != design.PilotRoom())
            {
                Footprint(over->x, over->y, over->w, over->h, false);
                std::ostringstream value;
                value << "+" << Layout::RoomPrice(over->w * over->h);
                Text(13, rx + rw / 2, ry + rh / 2 - 7, value.str(), 1.f, 0.9f, 0.37f);
            }
            else Outline(rx - 2, ry - 2, rw + 4, rh + 4, 3, 1.f, 0.3f, 0.25f);
            return;
        }

        bool good = true;
        if (tool == TOOL_SYSTEMS)
        {
            int id = heldNew != -1 ? heldNew : heldSystem;
            int half = HalfAt(design, *over, mouse, id);
            Layout next = design;
            bool halved = false;
            if (id == -1)
            {
                id = design.SystemAt(over->key, half);
                if (id == -1) return;
                good = over->key != design.PilotRoom();
                halved = design.Shared(over->key);
            }
            else
            {
                if (heldNew == -1) good = next.MoveSystem(id, heldFrom, over->key, half);
                else
                {
                    good = over->key != design.PilotRoom() && next.CanHold(over->key, id);
                    if (good) next.PutSystem(id, -1, over->key, half);
                }
                halved = good && next.Shared(over->key);
            }
            if (halved) // outline only the half it would take
            {
                bool lower = next.lower.count(id) != 0;
                if (next.SideBySide(over->key)) { rw /= 2; if (lower) rx += rw; }
                else { rh /= 2; if (lower) ry += rh; }
            }
        }
        if (good) Outline(rx - 2, ry - 2, rw + 4, rh + 4, 3, 1.f, 0.9f, 0.37f);
        else Outline(rx - 2, ry - 2, rw + 4, rh + 4, 3, 1.f, 0.3f, 0.25f);
    }
}

// Names of the systems in the room under the mouse
static void DrawTooltip(Point mouse)
{
    if (!Inside(mouse, GRID_X, GRID_Y, cols * TILE, rows * TILE)) return;
    int key = design.RoomAt((mouse.x - GRID_X) / TILE, (mouse.y - GRID_Y) / TILE);
    std::set<int> ids = SystemsIn(design, key);
    if (ids.empty()) return;

    ShipManager* ship = G_->GetWorld()->playerShip->shipManager;
    int x = mouse.x + 18, y = mouse.y + 18;
    int w = 190, h = 12 + 18 * (int)ids.size();
    if (x + w > 1270) x = mouse.x - w - 10;
    Panel(x, y, w, h);
    int line = 0;
    for (int id : ids)
    {
        std::string name = ShipSystem::SystemIdToName(id);
        if (!Owns(ship, id)) name += " (on Apply)";
        Text(10, x + w / 2, y + 8 + 18 * line++, name, 1.f, 1.f, 1.f);
    }
}

static void DrawEffects()
{
    long long now = Now();
    for (size_t i = flashes.size(); i-- > 0;)
    {
        const Flash& f = flashes[i];
        float t = (now - f.start) / 450.f;
        if (t >= 1.f) { flashes.erase(flashes.begin() + i); continue; }
        int grow = (int)(t * 14);
        Box(f.x, f.y, f.w, f.h, f.r, f.g, f.b, 0.55f * (1.f - t));
        Outline(f.x - grow, f.y - grow, f.w + 2 * grow, f.h + 2 * grow, 3, f.r, f.g, f.b, 1.f - t);
    }
    for (size_t i = popups.size(); i-- > 0;)
    {
        const Popup& p = popups[i];
        float t = (now - p.start) / 900.f;
        if (t >= 1.f) { popups.erase(popups.begin() + i); continue; }
        float fade = t < 0.6f ? 1.f : (1.f - t) / 0.4f;
        int y = p.y - (int)(t * 35);
        Text(13, p.x + 2, y + 2, p.text, 0.f, 0.f, 0.f, fade);
        Text(13, p.x, y, p.text, p.r, p.g, p.b, fade);
    }
}

// Bought systems waiting for a room
static void DrawTray()
{
    if (waiting.empty()) return;
    Panel(TRAY_X, TRAY_Y, TRAY_W, 50 + (int)waiting.size() * TRAY_STEP);
    Text(12, TRAY_X + TRAY_W / 2, TRAY_Y + 12, "NEW SYSTEMS", 1.f, 0.9f, 0.37f);
    for (size_t i = 0; i < waiting.size(); ++i)
    {
        int id = waiting[i];
        std::string label = ShipSystem::SystemIdToName(id);
        auto shape = systemShapes.find(id);
        if (shape != systemShapes.end()) label += shape->second.first * shape->second.second == 4 ? " (2x2)" : shape->second.first * shape->second.second == 2 ? " (2 sq)" : "";
        if (design.systems.count(id)) label += " - placed";
        DrawButton(TRAY_X + 10, TRAY_Y + 40 + (int)i * TRAY_STEP, TRAY_W - 20, label, heldNew == id);
    }
}

static std::string Pretty(int id)
{
    std::string name = ShipSystem::SystemIdToName(id);
    for (char& c : name) if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
    return name;
}

// One card in the shop
static void DrawCard(int x, int y, Point mouse, bool confirm)
{
    bool hover = Inside(mouse, x, y, CARD_W, CARD_H);
    if (hover) hoveredButton = x * 10000 + y;
    if (hover) Clipped(x - 2, y - 2, CARD_W + 4, CARD_H + 4, 1.f, 0.9f, 0.37f, 0.45f);
    if (hover || confirm) Clipped(x, y, CARD_W, CARD_H, 1.f, 0.9f, 0.37f);
    else Clipped(x, y, CARD_W, CARD_H, 0.92f, 0.96f, 0.9f);
}

// The buy page or the sell page, shown where the grid usually is
static void DrawShop(Point mouse)
{
    Box(228, 184, 824, 300, 0.35f, 0.46f, 0.49f);
    Box(230, 186, 820, 296, 0.07f, 0.11f, 0.15f);

    std::ostringstream title;
    bool green = false;
    if (SellPage())
    {
        title << (AugmentPage() ? "SELL YOUR AUGMENTS" : "SELL YOUR SYSTEMS") << "  -  " << SellPercent() << "% OF VALUE";
        if (SellPercent() > 50) { title << "  (CARGO TELEPORTER)"; green = true; }
    }
    else
    {
        title << (AugmentPage() ? "AUGMENTS FOR SALE" : "SYSTEMS FOR SALE");
        if (Discount()) { title << "  -  " << Discount() << "% OFF"; green = true; }
    }
    if (green) Text(12, 640, 192, title.str(), 0.5f, 1.f, 0.5f);
    else Text(12, 640, 192, title.str(), 1.f, 0.9f, 0.37f);

    size_t count = 0;
    if (AugmentPage())
    {
        std::vector<AugRow> list = AugmentRows(SellPage());
        count = list.size();
        int pages = AugmentPages(count);
        if (augPage >= pages) augPage = pages - 1;
        for (int j = 0; j < PAGE_SIZE; ++j)
        {
            size_t i = augPage * PAGE_SIZE + j;
            if (i >= list.size()) break;
            int x = CardX(j), y = CardY(j);
            bool confirm = confirmAug == list[i].name;
            DrawCard(x, y, mouse, confirm);
            std::ostringstream price;
            if (!SellPage()) price << list[i].price << " scrap";
            else if (confirm) price << "Click again: +" << list[i].price;
            else price << "Sell for +" << list[i].price;
            std::string name = list[i].title;
            for (char& c : name) if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
            Text(10, x + CARD_W / 2, y + 8, name, 0.13f, 0.18f, 0.2f);
            Text(10, x + CARD_W / 2, y + 27, price.str(), 0.13f, 0.18f, 0.2f);
        }
        if (pages > 1)
        {
            std::ostringstream label;
            label << (augPage + 1) << " / " << pages;
            DrawButton(PREV_X, PAGER_Y, PAGER_W, "< PREVIOUS", false);
            DrawButton(NEXT_X, PAGER_Y, PAGER_W, "NEXT >", false);
            Text(12, 640, PAGER_Y + 8, label.str(), 1.f, 1.f, 1.f);
        }
    }
    else
    {
        std::vector<ShopRow> list = PageRows();
        count = list.size();
        for (size_t i = 0; i < list.size(); ++i)
        {
            int x = CardX(i), y = CardY(i), id = list[i].id;
            bool confirm = confirmSell == id;
            DrawCard(x, y, mouse, confirm);
            DrawSystemIcon(id, x + 28, y + CARD_H / 2, 36, true);
            std::ostringstream price;
            if (!SellPage()) price << list[i].price << " scrap";
            else if (confirm) price << "Click again: +" << list[i].price;
            else price << "Sell for +" << list[i].price;
            std::string name = Pretty(id);
            if (list[i].state == SHOP_WAITING) name += " (not installed)";
            Text(10, x + CARD_W / 2 + 16, y + 8, name, 0.13f, 0.18f, 0.2f);
            Text(10, x + CARD_W / 2 + 16, y + 27, price.str(), 0.13f, 0.18f, 0.2f);
        }
    }
    if (!count)
    {
        Text(12, 640, 300, SellPage() ? "Nothing to sell." : "There is nothing left to buy.", 0.7f, 0.78f, 0.78f);
    }
}

static void DrawSparks()
{
    long long now = Now();
    for (size_t i = sparks.size(); i-- > 0;)
    {
        const Spark& p = sparks[i];
        int age = (int)(now - p.start);
        if (age >= p.life) { sparks.erase(sparks.begin() + i); continue; }
        float t = age / 1000.f, fade = 1.f - (float)age / p.life;
        int x = (int)(p.x + p.vx * t), y = (int)(p.y + p.vy * t + 0.5f * p.gravity * t * t);
        Box(x - 1, y - 1, p.size + 2, p.size + 2, p.r, p.g, p.b, 0.25f * fade); // glow
        Box(x, y, p.size, p.size, p.r, p.g, p.b, fade);
    }
}

// A scanner line over the blueprint and blinking lights on the window
static void DrawAmbience()
{
    long long now = Now();
    int width = tool == TOOL_SHOP ? 0 : cols * TILE, height = rows * TILE;
    int scan = (int)((now % 3200) * (long long)width / 3200);
    for (int i = 0; i < 8 && width; ++i)
    {
        int x = scan - i * 4;
        if (x >= 0) Box(GRID_X + x, GRID_Y, 4, height, 0.4f, 0.85f, 1.f, 0.16f * (8 - i) / 8.f);
    }

    static const int lights[4][2] = {{228, 71}, {1044, 71}, {228, 640}, {1044, 640}};
    for (int i = 0; i < 4; ++i)
    {
        bool lit = ((now / 600) + i) % 2 == 0;
        if (lit) Box(lights[i][0] - 3, lights[i][1] - 3, 14, 14, 1.f, 0.75f, 0.25f, 0.25f);
        Box(lights[i][0], lights[i][1], 8, 8, 1.f, 0.75f, 0.25f, lit ? 1.f : 0.3f);
    }
}

static void DrawBackground()
{
    // The ship selection screen's background
    GL_Primitive* background = G_->GetCApp()->menu.shipBuilder.baseImage;
    Box(0, 0, 1280, 720, 0.04f, 0.06f, 0.08f);
    if (background) CSurface::GL_RenderPrimitive(background);
    Box(0, 0, 1280, 720, 0.f, 0.f, 0.f, 0.35f);
}

static void DrawRepair()
{
    hoveredButton = 0;
    long long now = Now();
    DrawBackground();
    Panel(390, 210, 500, 290);
    Clipped(530, 189, 220, 42, 0.85f, 0.9f, 0.88f);
    Text(14, 640, 194, "REPAIRS", 0.13f, 0.18f, 0.2f);

    const std::pair<int, int>& hull = G_->GetWorld()->playerShip->shipManager->ship.hullIntegrity;
    int scrap = G_->GetWorld()->playerShip->shipManager->currentScrap;
    std::ostringstream state, cost, have;
    state << "Hull " << hull.first << " of " << hull.second << "   (" << HullDamage() << " damage)";
    cost << "Repair cost: " << RepairCost() << " scrap  (" << RepairRate() << " per point)";
    have << "You have: " << scrap << " scrap";
    Text(12, 640, 262, state.str(), 1.f, 1.f, 1.f);
    if (RepairCost() > scrap) Text(13, 640, 300, cost.str(), 1.f, 0.35f, 0.3f);
    else Text(13, 640, 300, cost.str(), 1.f, 0.9f, 0.37f);
    Text(10, 640, 336, have.str(), 0.7f, 0.78f, 0.78f);
    if (G_->GetWorld()->playerShip->shipManager->HasAugmentation("AE_REPAIR_KIT"))
    {
        Text(10, 640, 354, "Hull Repair Kit: repairs are half price", 0.5f, 1.f, 0.5f);
    }

    Clipped(410, 380, 460, 34, 0.2f, 0.27f, 0.3f);
    if (refusedAt && now - refusedAt < 350)
    {
        int shake = (int)(8.f * std::sin((now - refusedAt) * 0.07f) * (1.f - (now - refusedAt) / 350.f));
        Text(10, 640 + shake, 390, message, 1.f, 0.35f, 0.3f);
    }
    else Text(10, 640, 390, message, 1.f, 1.f, 1.f);

    DrawButton(PAY_X, REPAIR_Y, REPAIR_W, "REPAIR AND ENTER", false);
    DrawButton(LEAVE_X, REPAIR_Y, REPAIR_W, "LEAVE", false);
    DrawSparks();
    if (hoveredButton && hoveredButton != lastHoveredButton) HangarSound("hoverBeep");
    lastHoveredButton = hoveredButton;
    CSurface::GL_SetColor(GL_Color(1.f, 1.f, 1.f, 1.f));
}

static void DrawEditor()
{
    if (repairOpen)
    {
        DrawRepair();
        return;
    }
    hoveredButton = 0;
    Point mouse = G_->GetMouseControl()->position;
    long long now = Now();

    DrawBackground();
    Panel(220, 63, 840, 590);
    Clipped(530, 42, 220, 42, 0.85f, 0.9f, 0.88f);
    Text(14, 640, 47, "HANGAR", 0.13f, 0.18f, 0.2f); // centred in the tab
    for (int i = 0; i < TOOL_COUNT; ++i) DrawButton(TOOL_X + i * TOOL_STEP, TOOL_Y, TOOL_W, toolNames[i], tool == i);

    // The options that belong to the chosen category
    if (tool == TOOL_ADD)
    {
        for (int i = 0; i < SHAPE_COUNT; ++i)
        {
            std::ostringstream label;
            label << roomShapes[i].w << "x" << roomShapes[i].h << "   " << Layout::RoomPrice(roomShapes[i].w * roomShapes[i].h);
            DrawButton(SHAPE_X + i * SHAPE_STEP, SUB_Y, SHAPE_W, label.str(), addShape == i);
        }
    }
    else if (tool == TOOL_SHOP)
    {
        static const char* tabs[4] = {"BUY SYSTEMS", "SELL SYSTEMS", "BUY AUGMENTS", "SELL AUGMENTS"};
        for (int i = 0; i < 4; ++i) DrawButton(TAB_X + i * TAB_STEP, SUB_Y, TAB_W, tabs[i], shopPage == i);
    }
    else
    {
        const char* hint = tool == TOOL_MOVE ? "Moving a room costs 15 scrap" :
                           tool == TOOL_SELL ? "A sold room gives back 5 scrap per square" :
                           tool == TOOL_DOORS ? "A new door costs 5 scrap. Removing one is free" :
                                                "Moving a system costs 15 scrap. Installing a new one is free";
        Text(10, 640, SUB_Y + 8, hint, 0.7f, 0.78f, 0.78f);
    }

    if (tool == TOOL_SHOP) DrawShop(mouse);
    else
    {
        // Blueprint-style grid
        Box(GRID_X - 8, GRID_Y - 8, cols * TILE + 16, rows * TILE + 16, 0.35f, 0.46f, 0.49f);
        Box(GRID_X - 6, GRID_Y - 6, cols * TILE + 12, rows * TILE + 12, 0.07f, 0.11f, 0.15f);
        for (int x = 0; x <= cols; ++x) Box(GRID_X + x * TILE, GRID_Y, 1, rows * TILE, 0.35f, 0.55f, 0.65f, 0.3f);
        for (int y = 0; y <= rows; ++y) Box(GRID_X, GRID_Y + y * TILE, cols * TILE, 1, 0.35f, 0.55f, 0.65f, 0.3f);

        for (const LRoom& r : design.rooms) DrawRoom(r);
        // Sparks crackle around a room that has been picked up
        const LRoom* lifted = design.Lookup(held);
        if (lifted && now - lastWeld > 140)
        {
            lastWeld = now;
            Burst(GRID_X + lifted->x * TILE + std::rand() % (lifted->w * TILE), GRID_Y + (lifted->y + (std::rand() % 2) * lifted->h) * TILE,
                  3, 1.f, 0.85f, 0.4f, 70.f);
        }
        for (const LDoor& d : design.doors) DrawDoor(d, 1.f, 0.59f, 0.19f, 1.f);
        for (const LRoom& r : design.rooms)
        {
            if (design.RoomHasDoor(r.key) && design.Touches(r.key)) continue;
            Outline(GRID_X + r.x * TILE - 2, GRID_Y + r.y * TILE - 2, r.w * TILE + 4, r.h * TILE + 4, 3, 1.f, 0.3f, 0.25f);
        }
        DrawPreview(mouse);
    }

    int scrap = G_->GetWorld()->playerShip->shipManager->currentScrap;
    int cost = Price(design);
    shownCost += (cost - shownCost) * 0.2f; // the price counts up or down
    if (std::fabs(cost - shownCost) < 0.6f) shownCost = (float)cost;
    std::ostringstream money;
    int shown = (int)std::floor(shownCost + 0.5f);
    if (cost < 0) money << "You get: " << (shown < 0 ? -shown : shown) << " scrap     You have: " << scrap;
    else money << "Cost: " << (shown > 0 ? shown : 0) << " scrap     You have: " << scrap;
    if (cost > scrap) money << "     NOT ENOUGH";
    // Prices in one strip, instructions in another
    Clipped(300, 494, 680, 48, 0.08f, 0.12f, 0.14f);
    Clipped(300, 550, 680, 34, 0.2f, 0.27f, 0.3f);
    if (cost > scrap) Text(13, 640, 498, money.str(), 1.f, 0.35f, 0.3f);
    else if (cost < 0) Text(13, 640, 498, money.str(), 0.5f, 1.f, 0.5f);
    else Text(13, 640, 498, money.str(), 1.f, 0.9f, 0.37f);

    // What the design does to the ship
    const Layout& original = OriginalLayout("data/" + G_->GetWorld()->playerShip->shipManager->myBlueprint.layoutFile + ".txt");
    int penalty = original.rooms.empty() ? 0 : design.Drag() - original.Drag();
    if (penalty < 0) penalty = 0;
    std::ostringstream stats;
    std::vector<std::pair<int, int>> halves;
    int maxHull = design.Expand(halves).MaxHull();
    stats << "Max hull: " << maxHull;
    if (maxHull != currentFile.MaxHull()) stats << " (now " << currentFile.MaxHull() << ")";
    stats << "     Evasion: " << (penalty ? "-" : "") << penalty << "%     Airlocks: " << design.Airlocks() << " of " << original.Airlocks() << " needed";
    if (design.Airlocks() < original.Airlocks()) Text(10, 640, 520, stats.str(), 1.f, 0.35f, 0.3f);
    else Text(10, 640, 520, stats.str(), 1.f, 1.f, 1.f);

    // A refused action shakes the message
    if (refusedAt && now - refusedAt < 350)
    {
        int shake = (int)(8.f * std::sin((now - refusedAt) * 0.07f) * (1.f - (now - refusedAt) / 350.f));
        Text(12, 640 + shake, 560, message, 1.f, 0.35f, 0.3f);
    }
    else Text(12, 640, 560, message, 1.f, 1.f, 1.f);

    DrawButton(APPLY_X, BOTTOM_Y, BOTTOM_W, "APPLY", false);
    DrawButton(CANCEL_X, BOTTOM_Y, BOTTOM_W, "CANCEL", false);
    std::ostringstream reset;
    reset << "RESET SHIP";
    if (ResetPrice()) reset << "  -" << ResetPrice();
    DrawButton(RESET_X, BOTTOM_Y, BOTTOM_W, reset.str(), false);

    DrawTray();
    DrawAmbience();
    DrawEffects();
    DrawSparks();
    if (tool != TOOL_SHOP) DrawTooltip(mouse);
    if (hoveredButton && hoveredButton != lastHoveredButton) HangarSound("hoverBeep");
    lastHoveredButton = hoveredButton;

    // Fade in when the hangar opens
    float fade = 1.f - (now - openedAt) / 300.f;
    if (fade > 0.f) Box(0, 0, 1280, 720, 0.f, 0.f, 0.f, fade > 1.f ? 1.f : fade);
    CSurface::GL_SetColor(GL_Color(1.f, 1.f, 1.f, 1.f));
}

// Shown over the game after a refit
static void DrawBanner()
{
    if (!bannerAt) return;
    long long age = Now() - bannerAt;
    WorldManager* world = G_->GetWorld();
    if (age >= 1800 || !world || !world->bStartedGame) { bannerAt = 0; return; }

    float fade = age < 1300 ? 1.f : (1800 - age) / 500.f;
    static long long burstFor = 0;
    if (burstFor != bannerAt)
    {
        burstFor = bannerAt;
        sparks.clear();
        for (int x = 380; x <= 900; x += 65) Burst(x, 245, 14, 1.f, 0.85f, 0.35f, 230.f);
    }
    if (age < 400) Box(0, 0, 1280, 720, 1.f, 1.f, 1.f, 0.6f * (1.f - age / 400.f));
    int half = age < 200 ? (int)(age * 1.4f) : 280;
    Box(640 - half, 215, 2 * half, 60, 0.13f, 0.18f, 0.2f, 0.9f * fade);
    Box(640 - half, 215, 2 * half, 3, 0.85f, 0.9f, 0.88f, fade);
    Box(640 - half, 272, 2 * half, 3, 0.85f, 0.9f, 0.88f, fade);
    if (age >= 200) Text(14, 640, 228, bannerText, 1.f, 0.9f, 0.37f, fade);
    DrawSparks();
    CSurface::GL_SetColor(GL_Color(1.f, 1.f, 1.f, 1.f));
}

// ---- Hooks ----

HOOK_METHOD(MouseControl, OnRender, () -> void)
{
    LOG_HOOK("HOOK_METHOD -> MouseControl::OnRender -> Begin (LayoutReload.cpp)\n")
    if (editorOpen) DrawEditor();
    else DrawBanner();
    super(); // the cursor is drawn on top
}

// Anything newly acquired is taken off the ship until the player gives it a room
static void TrackSystems()
{
    WorldManager* world = G_->GetWorld();
    if (!world || !world->bStartedGame || !world->playerShip) return;
    ShipManager* ship = world->playerShip->shipManager;

    // Start again for a new run or a different ship
    int shipCode = 7;
    for (char c : ship->myBlueprint.blueprintName) shipCode = (shipCode * 31 + (unsigned char)c) % 1000003;
    if (playerVariables["ft_ship"] != shipCode)
    {
        playerVariables["ft_ship"] = shipCode;
        playerVariables["ft_hull_set"] = 0;
        for (int id = 0; id < MAX_SYSTEM_ID; ++id)
        {
            playerVariables[Var("ft_own_", id)] = Owns(ship, id) ? 1 : 0;
            playerVariables[Var("ft_new_", id)] = 0;
        }
        return;
    }

    bool lost = false; // a system disappearing means the new one replaces it
    for (int id = 0; id < MAX_SYSTEM_ID; ++id)
    {
        if (playerVariables[Var("ft_own_", id)] == 1 && !Owns(ship, id))
        {
            playerVariables[Var("ft_own_", id)] = 0;
            lost = true;
        }
    }

    std::vector<int> bought;
    for (ShipSystem* sys : ship->vSystemList)
    {
        int id = sys->GetId();
        if (id < 0 || id >= MAX_SYSTEM_ID) continue;
        if (playerVariables[Var("ft_own_", id)] == 1) continue;
        // Replacements and artillery install as normal
        if (lost || id == 11)
        {
            playerVariables[Var("ft_own_", id)] = 1;
            playerVariables[Var("ft_new_", id)] = 0;
        }
        else if (!ship->current_target && !ship->bJumping) bought.push_back(id);
    }

    for (int id : bought)
    {
        ship->RemoveSystem(id);
        playerVariables[Var("ft_new_", id)] = 1;
        Banner("BOUGHT - INSTALL IN HANGAR (F7)");
    }
}

HOOK_METHOD(SystemStoreBox, CanHold, () -> bool)
{
    LOG_HOOK("HOOK_METHOD -> SystemStoreBox::CanHold -> Begin (LayoutReload.cpp)\n")
    bool can = super();
    if (!can || !shopper || shopper->iShipId != 0) return can;
    if (IsWaiting(itemId)) return false; // already bought

    return UnderSystemLimit(shopper, itemId);
}

HOOK_METHOD(CommandGui, OnLoop, () -> void)
{
    LOG_HOOK("HOOK_METHOD -> CommandGui::OnLoop -> Begin (LayoutReload.cpp)\n")
    super();
    if (editorOpen)
    {
        if (!G_->GetWorld()->bStartedGame) editorOpen = false;
        return;
    }
    // Leaving the beacon ends any discount and unused hangar visit
    WorldManager* current = G_->GetWorld();
    if (current->bStartedGame && current->playerShip && current->playerShip->shipManager->bJumping)
    {
        playerVariables["ft_discount"] = 0;
        playerVariables["ft_hangar"] = 0;
    }
    TrackSystems();
    SyncHull();
    auto request = playerVariables.find("ft_hangar");
    if (request != playerVariables.end() && request->second == 1 && CanUseHangar(this))
    {
        request->second = 0;
        EnterHangar();
    }
}

HOOK_METHOD(CommandGui, IsPaused, () -> bool)
{
    LOG_HOOK("HOOK_METHOD -> CommandGui::IsPaused -> Begin (LayoutReload.cpp)\n")
    if (editorOpen) return true;
    return super();
}

HOOK_METHOD(CommandGui, KeyDown, (SDLKey key, bool shiftHeld) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CommandGui::KeyDown -> Begin (LayoutReload.cpp)\n")
    super(key, shiftHeld);
    if (key == SDLK_F7 && !editorOpen && CanUseHangar(this)) EnterHangar();
}

// While the editor is open, nothing underneath receives input
HOOK_METHOD(CApp, OnKeyDown, (SDLKey key) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CApp::OnKeyDown -> Begin (LayoutReload.cpp)\n")
    if (!editorOpen) { super(key); return; }
    if (key == SDLK_ESCAPE || key == SDLK_F7)
    {
        editorOpen = false;
        HangarSound("moreInfoOff");
    }
}

HOOK_METHOD(CApp, OnLButtonDown, (int x, int y) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CApp::OnLButtonDown -> Begin (LayoutReload.cpp)\n")
    if (!editorOpen) { super(x, y); return; }
    ClickEditor(G_->GetMouseControl()->position);
}

HOOK_METHOD(CApp, OnRButtonDown, (int x, int y) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CApp::OnRButtonDown -> Begin (LayoutReload.cpp)\n")
    if (!editorOpen) { super(x, y); return; }
    held = -1;
    heldNew = -1;
    heldSystem = -1;
    confirmSell = -1;
}

HOOK_METHOD(CApp, OnLButtonUp, (int x, int y) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CApp::OnLButtonUp -> Begin (LayoutReload.cpp)\n")
    if (!editorOpen) super(x, y);
}

HOOK_METHOD(CApp, OnRButtonUp, (int x, int y) -> void)
{
    LOG_HOOK("HOOK_METHOD -> CApp::OnRButtonUp -> Begin (LayoutReload.cpp)\n")
    if (!editorOpen) super(x, y);
}

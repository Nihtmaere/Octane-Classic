// Octane - Mod Shop (1.2.0): four short pages (Performance, Body, Wheels & Tires, Style) where Left / Right changes a part of
// the vehicle you're in at once, and Select lists every choice.
//
// Kerosene 0.11.1's Mod Shop showed every slot and every part the game lists: 387 slots and 18,000 parts on an ordinary car,
// most of them the game's own building blocks ("Engine Tune 36" under Suspension). Here:
//   - kRows names the slots worth a row, in a shop's order;
//   - a row offers the parts the game has a name for, which are the ones its shops sell, and where noted a part numbered in
//     its own slot ("Hood 3", the model's own). Made-up names of another slot's pieces, damaged parts and nameless ones
//     stay out (quality()). A row with nothing to offer isn't shown;
//   - rims and tires come from the game's whole catalog: for most cars its own list has one useless rim (Kerosene's #146);
//   - the first choice of every row is Stock, what the vehicle had before Octane changed it.
//
// The fitting is Kerosene 0.11.1's (Gamen0ut's pull request #133, issue #128 by fraustiz; the method from menyoo-dx12, MIT):
// what's in the slot off, the new part on (fit native 0xF8D9720AB9633C40), checked in its slot 0.4 s later; a part the native
// didn't take is tried once more with the game's add routine (vmods::addPart). Saved Vehicles uses it too. Slot names, part
// names and the models' kits come from data\vehicle_parts.txt (tools/re/gen_vehicle_data.py). Everything on the UI fiber, except
// fits made by a job (Saved Vehicles), which only queue their checks.
#include "kerosene.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <unordered_map>

namespace vshop {
namespace {
constexpr uint64_t kGetSlot = 0x5F92584040AFFA8Bull;
constexpr uint64_t kFit = 0xF8D9720AB9633C40ull;
constexpr uint64_t kRemove = 0xBAF45734DD937C4Eull;

// ---- data\vehicle_parts.txt -------------------------------------------------------------------------------------
struct SlotInfo { uint32_t hash = 0; std::string name; };
std::vector<SlotInfo> g_slots;
std::unordered_map<uint32_t, size_t> g_slotIndex;    // hash -> g_slots
std::unordered_map<uint32_t, std::string> g_parts;   // item hash -> English name
std::map<std::string, std::vector<Kit>> g_kits;      // model -> its kits, its own first
bool g_loaded = false;
bool g_missing = false;  // data\vehicle_parts.txt isn't there (Kerosene.asi copied without its data folder)

// The game's text marks letters drawn in lower case ("10~case_lower~s~case_end~ Rims"): the marks go.
std::string plain(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); ++i) {
        const size_t end = in[i] == '~' ? in.find('~', i + 1) : std::string::npos;
        if (end != std::string::npos) i = end;
        else out += in[i];
    }
    return out;
}

void load() {
    if (g_loaded) return;
    g_loaded = true;
    const std::wstring path = util::dataDir() + L"vehicle_parts.txt";
    const std::vector<std::string> lines = util::readLines(path);
    for (const std::string& l : lines) {
        if (l.size() < 3 || l[1] != '|') continue;
        const std::vector<std::string> p = util::split(l, '|');
        if (l[0] == 'P' && p.size() >= 3) {
            g_parts[uint32_t(strtoul(p[1].c_str(), nullptr, 16))] = plain(p[2]);
        } else if (l[0] == 'S' && p.size() >= 4) {
            SlotInfo s;
            s.hash = uint32_t(strtoul(p[1].c_str(), nullptr, 16));
            s.name = p[3];
            if (!g_slotIndex.count(s.hash)) {
                g_slotIndex[s.hash] = g_slots.size();
                g_slots.push_back(s);
            }
        } else if (l[0] == 'K' && p.size() >= 4) {
            Kit k;
            k.kit = uint32_t(strtoul(p[2].c_str(), nullptr, 16));
            k.name = p[3];
            if (p.size() >= 5)
                for (const std::string& h : util::split(p[4], ','))
                    if (const uint32_t v = uint32_t(strtoul(util::trim(h).c_str(), nullptr, 16))) k.presets.push_back(v);
            g_kits[p[1]].push_back(k);
        }
    }
    util::log("mod shop: %s: %zu slots, %zu part names, %zu models' kits", util::toUtf8(path).c_str(), g_slots.size(),
              g_parts.size(), g_kits.size());
    if (g_slots.empty()) {
        g_missing = true;
        util::notify("Kerosene\\vehicle_parts.txt is missing: copy Octane's whole data folder, not only Kerosene.asi "
                     "(the Mod Shop can't name or group anything without it)");
    }
}

// ---- reading and fitting ------------------------------------------------------------------------------------------
bool natives() { return game::nativeOk(kGetSlot) && game::nativeOk(kFit) && game::nativeOk(kRemove); }
void nativeFit(const Vehicle& v, uint32_t item) { vh::invoke<void>(kFit, v, uint64_t(item), uint64_t(0)); }
void nativeRemove(const Vehicle& v, uint32_t item) { vh::invoke<void>(kRemove, v, uint64_t(item)); }

// The car's mod component, found once a second at most: finding it checks the memory it reads,
// and a page reads several slots.
struct InfoCache { Vehicle v; vmods::Info in; bool ok = false; double at = 0; };
InfoCache g_info;
const vmods::Info* infoOf(const Vehicle& v) {
    const double now = util::now();
    if (g_info.v != v || now >= g_info.at) {
        g_info.v = v;
        g_info.at = now + 1.0;
        g_info.ok = game::exists(v) && vmods::inspect(Entity(v), &g_info.in) && g_info.in.ecs;
    }
    return g_info.ok ? &g_info.in : nullptr;
}

bool gameAdd(const Vehicle& v, uint32_t item) {
    const vmods::Info* info = infoOf(v);
    if (!info || !info->compC1E) return false;
    const vmods::Info& in = *info;
    uint64_t def = 0;
    if (!vmods::findItems(&item, 1, &def) || !def) return false;
    return vmods::addPart(in, def);
}

// The parts Kerosene changed on a car, as they were before (Back to Stock). The last six cars.
struct Stock { Vehicle v; std::map<uint32_t, uint32_t> items; };
std::vector<Stock> g_stock;
Stock* stockOf(const Vehicle& v, bool make) {
    for (Stock& s : g_stock)
        if (s.v == v) return &s;
    if (!make) return nullptr;
    if (g_stock.size() >= 6) g_stock.erase(g_stock.begin());
    g_stock.push_back({v, {}});
    return &g_stock.back();
}
void rememberStock(const Vehicle& v, uint32_t slot, int64_t cur) {
    if (cur < 0) return;  // unknown: nothing to put back
    Stock* s = stockOf(v, true);
    if (!s->items.count(slot)) s->items[slot] = uint32_t(cur);
}

// Fits waiting for their check, and batches (Full Upgrade, a saved vehicle) that say how many took when all are checked.
struct Pending { Vehicle v; uint32_t slot = 0, item = 0; double at = 0; bool added = false; int batch = 0; };
struct Batch { int id = 0; std::string what; int total = 0, done = 0, took = 0; };
std::vector<Pending> g_pending;
std::vector<Batch> g_batches;
int g_nextBatch = 1, g_openBatch = 0;
bool g_saidRefused = false;

void finish(int batch, bool took) {
    if (!batch) return;
    for (size_t i = 0; i < g_batches.size(); ++i) {
        Batch& b = g_batches[i];
        if (b.id != batch) continue;
        ++b.done;
        b.took += took ? 1 : 0;
        if (b.done >= b.total) {
            util::log("mod shop: %s: %d of %d parts in their slots", b.what.c_str(), b.took, b.total);
            util::notify(i18n::tr("%s: %d of %d parts on").c_str(), b.what.c_str(), b.took, b.total);
            g_batches.erase(g_batches.begin() + long(i));
        }
        return;
    }
}

// ---- the rows -------------------------------------------------------------------------------------------------------
enum Group { kPerformance, kBody, kWheels, kStyle, kGroupCount };
const char* const kGroups[] = {"Performance", "Body", "Wheels & Tires", "Style"};

enum From : int {
    kNamed = 0,       // the parts the game has a name for
    kNumbered = 1,    // and the ones numbered in this slot ("Hood 3")
    kNameless = 2,    // and, when there are no others, nameless ones ("Brakes 2")
    kCatalog = 4,     // from the game's whole catalog, not the car's own list
    kUpgrade = 8,     // Full Upgrade fills it
};
struct Row { Group group; uint32_t slot; int from; };
const Row kRows[] = {
    {kPerformance, 0x1324C9DAu, kNamed | kUpgrade},              // Engine
    {kPerformance, 0x3A25339Au, kNamed | kNameless | kUpgrade},  // Brakes
    {kPerformance, 0x03BC4FB4u, kNamed | kUpgrade},              // Transmission
    {kPerformance, 0xDA2AA669u, kNamed | kUpgrade},              // Induction
    {kPerformance, 0xBA5DEDEEu, kNamed | kUpgrade},              // Air Intakes
    {kPerformance, 0xE6DE018Fu, kNamed},                         // Suspension
    {kBody, 0xE7A4B1F5u, kNumbered},                             // Front Bumper
    {kBody, 0x8D48FD33u, kNumbered},                             // Rear Bumper
    {kBody, 0xA0E3AB7Fu, kNumbered},                             // Side Skirts
    {kBody, 0x659DA09Bu, kNumbered},                             // Hood
    {kBody, 0xB55E9119u, kNumbered},                             // Trunk
    {kBody, 0x8CB81681u, kNumbered},                             // Spoiler
    {kBody, 0xEF9F3DC2u, kNumbered},                             // Fenders
    {kBody, 0xBC96A7E5u, kNumbered},                             // Roof
    {kBody, 0x80116E55u, kNumbered},                             // Exhaust
    {kBody, 0x7057084Cu, kNumbered},                             // Bull Bars
    {kWheels, 0x975AC445u, kNamed | kCatalog},                   // Rims
    {kWheels, 0x90C4FF07u, kNamed | kCatalog},                   // Tires
    {kWheels, 0x70CC453Cu, kNamed},                              // Wheel Size
    {kStyle, 0x805D8F10u, kNamed},                               // Livery / Wrap
    {kStyle, 0x75139CD6u, kNumbered},                            // Window Tint (Front)
    {kStyle, 0x312AAB15u, kNumbered},                            // Window Tint (Rear)
    {kStyle, 0x1EAD7C99u, kNumbered},                            // Headlight Tint
    {kStyle, 0x95786AEBu, kNumbered},                            // Tail Light Tint
    {kStyle, 0x5F2AC772u, kNumbered},                            // Plate Style
};

// What a part is to a shop: 0 one the game names, 1 numbered in this slot ("Hood 3"), 2 nameless, 3 not for sale (another
// slot's numbered piece, a damaged or factory part). The numbered names are vehicle_parts.txt's own, from file names.
int quality(uint32_t slot, uint32_t item) {
    load();
    const auto it = g_parts.find(item);
    if (it == g_parts.end() || it->second.empty()) return 2;
    const std::string n = util::lower(it->second);
    if (n.compare(0, 8, "damaged ") == 0 || n.compare(0, 8, "factory ") == 0) return 3;
    size_t end = n.size();
    while (end > 0 && n[end - 1] >= '0' && n[end - 1] <= '9') --end;
    if (end == n.size()) return 0;
    const std::string stem = util::trim(n.substr(0, end));
    const size_t space = stem.rfind(' ');
    const std::string last = space == std::string::npos ? stem : stem.substr(space + 1);
    if (last == "stage" || last == "level") return 0;  // "Engine Upgrade Stage 4"
    if (slot == 0x75139CD6u || slot == 0x312AAB15u) return stem.compare(0, 11, "window tint") == 0 ? 1 : 3;  // "Window Tint 1 3"
    if (slot == 0x5F2AC772u && stem == "plate") return 1;
    const auto s = g_slotIndex.find(slot);
    return s != g_slotIndex.end() && stem == util::lower(g_slots[s->second].name) ? 1 : 3;
}

// How good an upgrade is by its name: its stage or level, a full one over a part of it; 0 when the name doesn't say.
int rank(uint32_t item) {
    const std::string n = util::lower(partName(item));
    for (const std::string w : {"stage ", "level "}) {
        const size_t at = n.find(w);
        if (at != std::string::npos) return atoi(n.c_str() + at + w.size());
    }
    return n.compare(0, 5, "full ") == 0 ? 1 : 0;
}

// The game's catalog for the rows that use it, read once.
const std::vector<uint32_t>& catalogOf(uint32_t slot) {
    static std::map<uint32_t, std::vector<uint32_t>> s_bySlot;
    static bool s_read = false;
    if (!s_read) {
        s_read = true;
        std::vector<vmods::CatalogItem> all;
        vmods::catalog(&all);
        for (const vmods::CatalogItem& c : all)
            for (const Row& r : kRows)
                if ((r.from & kCatalog) && r.slot == c.slot) s_bySlot[c.slot].push_back(c.hash);
    }
    return s_bySlot[slot];
}

// The parts a row offers on this vehicle, without Stock.
std::vector<uint32_t> offered(const Row& r, const vmods::Info& in) {
    std::vector<uint32_t> all, out;
    vmods::slotParts(in, r.slot, &all);
    if (r.from & kCatalog) {
        const std::vector<uint32_t>& more = catalogOf(r.slot);
        all.insert(all.end(), more.begin(), more.end());
    }
    const int most = (r.from & kNumbered) ? 1 : 0;
    for (int pass = 0; pass < 2 && out.empty(); ++pass) {
        if (pass && !(r.from & kNameless)) break;
        for (uint32_t item : all) {
            const int q = quality(r.slot, item);
            if (pass ? q != 2 : q > most) continue;
            if (item && std::find(out.begin(), out.end(), item) == out.end()) out.push_back(item);
        }
    }
    if (r.group == kPerformance)
        std::stable_sort(out.begin(), out.end(), [](uint32_t a, uint32_t b) { return rank(a) < rank(b); });
    else if (r.from & kCatalog)
        std::stable_sort(out.begin(), out.end(), [](uint32_t a, uint32_t b) { return partName(a) < partName(b); });
    return out;
}

// ---- the vehicle, its choices ------------------------------------------------------------------------------------------
struct Choice { std::vector<uint32_t> items; std::vector<std::string> names; int idx = 0; };  // [0]: Stock
std::map<uint32_t, Choice> g_choices;  // by slot; never erased: the pages' list rows point at idx
Vehicle g_car;                         // the vehicle they're for
int g_group = 0;
uint32_t g_slot = 0;                   // the slot the choices page shows
// The change waiting to go on: holding Left / Right runs through the names and only the one you stop at is fitted.
struct Want { Vehicle v; uint32_t slot = 0, item = 0; double at = 0; };
Want g_want;
constexpr double kSettle = 0.2;

const Row* rowOf(uint32_t slot) {
    for (const Row& r : kRows) if (r.slot == slot) return &r;
    return nullptr;
}
uint32_t stockItem(const Vehicle& v, uint32_t slot) {
    if (Stock* s = stockOf(v, false)) {
        const auto it = s->items.find(slot);
        if (it != s->items.end()) return it->second;
    }
    const int64_t cur = readSlot(v, slot);
    return cur > 0 ? uint32_t(cur) : 0;
}
// The part a slot has, or is about to have.
int64_t comingItem(const Vehicle& v, uint32_t slot) {
    if (g_want.slot == slot && g_want.v == v) return int64_t(g_want.item);
    for (const Pending& p : g_pending)
        if (p.slot == slot && p.v == v) return int64_t(p.item);
    return readSlot(v, slot);
}
void readChoice(const Row& r, const Vehicle& v, const vmods::Info& in) {
    Choice& c = g_choices[r.slot];
    const uint32_t stock = stockItem(v, r.slot);
    c.items.assign(1, stock);
    c.names.assign(1, stock && quality(r.slot, stock) == 0 ? util::fmt(i18n::tr("Stock: %s").c_str(), partName(stock).c_str()) : i18n::tr("Stock"));
    for (uint32_t item : offered(r, in)) {
        if (item == stock) continue;
        c.items.push_back(item);
        c.names.push_back(g_parts.count(item) ? partName(item) : util::fmt("%s %zu", slotName(r.slot).c_str(), c.items.size() - 1));
    }
    const int64_t cur = comingItem(v, r.slot);
    c.idx = 0;
    for (size_t i = 1; i < c.items.size(); ++i)
        if (int64_t(c.items[i]) == cur) c.idx = int(i);
}

Vehicle needCar() {
    const Vehicle v = game::vehicle();
    if (!game::exists(v)) { util::notify("Get in a vehicle first"); return Vehicle{}; }
    if (!natives()) { util::notify("This game build doesn't have the mod item natives"); return Vehicle{}; }
    return v;
}

void fitWanted() {
    const Want w = g_want;
    g_want = Want{};
    if (!w.slot || !game::exists(w.v)) return;
    const Row* r = rowOf(w.slot);
    fit(w.v, w.slot, w.item, w.item == stockItem(w.v, w.slot) || (r && (r->from & kCatalog)));
}
void choose(uint32_t slot) {
    const Vehicle v = needCar();
    if (!v.valid()) return;
    if (v != g_car) return ui::refresh();  // another vehicle than the page was made for
    if (g_want.slot && g_want.slot != slot) fitWanted();
    const Choice& c = g_choices[slot];
    if (c.idx >= 0 && size_t(c.idx) < c.items.size()) g_want = {v, slot, c.items[size_t(c.idx)], util::now() + kSettle};
}

void fullUpgrade() {
    const Vehicle v = needCar();
    if (!v.valid()) return;
    const vmods::Info* in = infoOf(v);
    if (!in) return util::notify("The parts list can't be read on this game build (1.0.2.1 only)");
    const vmods::Info info = *in;
    fitWanted();
    beginBatch(i18n::tr("Full Upgrade"));
    int n = 0, already = 0;
    for (const Row& r : kRows) {
        if (!(r.from & kUpgrade)) continue;
        const std::vector<uint32_t> parts = offered(r, info);
        if (parts.empty()) continue;
        const uint32_t item = parts.back();  // sorted: the highest stage or level, else the last the game lists
        if (readSlot(v, r.slot) == int64_t(item)) { ++already; continue; }
        fit(v, r.slot, item, false);
        ++n;
    }
    endBatch();
    if (!n) util::notify(already ? i18n::tr("Already fully upgraded (%d slots)").c_str() : i18n::tr("The game lists no upgrade parts for this vehicle").c_str(), already);
}

void backToStock() {
    const Vehicle v = needCar();
    if (!v.valid()) return;
    g_want = Want{};
    Stock* s = stockOf(v, false);
    if (!s || s->items.empty()) return util::notify("Octane hasn't changed this vehicle's parts");
    const std::map<uint32_t, uint32_t> items = s->items;
    beginBatch(i18n::tr("Back to Stock"));
    int n = 0;
    for (const auto& kv : items)
        if (readSlot(v, kv.first) != int64_t(kv.second)) { fit(v, kv.first, kv.second, true); ++n; }
    endBatch();
    if (!n) util::notify("Already on its own parts");
}

// ---- pages -----------------------------------------------------------------------------------------------------------
int g_root = -1, g_groupPage = -1, g_choicePage = -1;

// The vehicle you're in, or a row that says why there's nothing to show.
const vmods::Info* carFor(ui::Menu& m) {
    load();
    g_car = game::vehicle();
    if (!game::exists(g_car)) {
        m.info("Get in a vehicle", "The Mod Shop changes the vehicle you're in.");
        return nullptr;
    }
    if (g_missing)
        m.info("vehicle_parts.txt is missing", "Copy Octane's whole data folder into mods\\Kerosene (not only Kerosene.asi): "
               "without it the Mod Shop can't name or group the parts.");
    const vmods::Info* in = infoOf(g_car);
    if (!in) m.info("This vehicle can't be changed", "Its parts are read from the game: build 1.0.2.1 only, and some vehicles have none.");
    return in;
}

void buildGroup(ui::Menu& m) {
    m.title = kGroups[g_group];
    const vmods::Info* in = carFor(m);
    if (!in) return;
    const vmods::Info info = *in;
    std::string counts;
    for (const Row& r : kRows) {
        if (r.group != g_group) continue;
        readChoice(r, g_car, info);
        Choice& c = g_choices[r.slot];
        counts += util::fmt(" %08X=%zu", r.slot, c.items.size() - 1);
        if (c.items.size() < 2) continue;
        const uint32_t slot = r.slot;
        m.list(slotName(slot), &c.idx, c.names, "Left / Right changes it on your vehicle. Select lists every choice.", [slot] { choose(slot); })
            .onEnter([slot] {
                g_slot = slot;
                ui::push(g_choicePage);
            });
    }
    util::log("mod shop: %s, %s: choices%s", models::vehicleName(game::modelOf(g_car)).c_str(), kGroups[g_group], counts.c_str());
    if (m.items.empty()) m.info("Nothing to change here", "The game has no parts of this kind for this vehicle.");
}

void buildChoices(ui::Menu& m) {
    m.title = slotName(g_slot);
    if (!game::exists(g_car) || game::vehicle() != g_car) {
        m.info("Get in a vehicle", "The Mod Shop changes the vehicle you're in.");
        return;
    }
    const uint32_t slot = g_slot;
    const Choice& c = g_choices[slot];
    for (size_t i = 0; i < c.names.size(); ++i)
        m.action(c.names[i], "Puts it on your vehicle.", [slot, i] {
             g_choices[slot].idx = int(i);
             choose(slot);
         })
            .val([slot, i] { return g_choices[slot].idx == int(i) ? i18n::tr("Fitted") : std::string(); });
}

void buildRoot(ui::Menu& m) {
    if (!carFor(m)) return;
    m.action("Full Upgrade", "The best engine, brakes, gearbox, turbo and intake the game has for this vehicle. Its looks stay "
             "as they are.", [] { fullUpgrade(); })
        .action("Back to Stock", "Puts back every part Octane changed on this vehicle (the last six vehicles you changed).",
                [] { backToStock(); });
    const char* const descs[] = {"Engine, brakes, transmission, turbo, intake and suspension.",
                                 "Bumpers, skirts, hood, trunk, spoiler, fenders, roof and exhaust.",
                                 "Rims, tires and wheel size.",
                                 "Liveries, window and light tints, and the plate's style. Any paint colour: Vehicle Modifications > Paint."};
    for (int g = 0; g < kGroupCount; ++g) m.link(kGroups[g], g_groupPage, descs[g], [g] { g_group = g; });
}
}  // namespace

// ---- shared ---------------------------------------------------------------------------------------------------------
std::string slotName(uint32_t slot) {
    load();
    const auto it = g_slotIndex.find(slot);
    return it == g_slotIndex.end() ? util::fmt(i18n::tr("Slot %08X").c_str(), slot) : i18n::tr(g_slots[it->second].name);
}

std::string partName(uint32_t item) {
    load();
    const auto it = g_parts.find(item);
    return it == g_parts.end() ? util::fmt(i18n::tr("Part %08X").c_str(), item) : it->second;
}

const std::vector<Kit>& kitsOf(const std::string& model) {
    static const std::vector<Kit> none;
    load();
    const auto it = g_kits.find(util::lower(model));
    return it == g_kits.end() ? none : it->second;
}

std::vector<uint32_t> knownSlots() {
    load();
    std::vector<uint32_t> out;
    for (const SlotInfo& s : g_slots) out.push_back(s.hash);
    return out;
}

int64_t readSlot(const Vehicle& v, uint32_t slot) {
    uint32_t item = 0;
    if (const vmods::Info* in = infoOf(v))
        if (vmods::slot(*in, slot, &item)) return item;
    if (!game::nativeOk(kGetSlot)) return -1;
    const uint32_t r = vh::invoke<uint32_t>(kGetSlot, v, uint64_t(slot));
    return r == slot ? -1 : int64_t(r);
}

void forgetCar() { g_info = InfoCache{}; }

void beginBatch(const std::string& what) { g_batches.push_back({g_openBatch = g_nextBatch++, what, 0, 0, 0}); }
void endBatch() {
    for (size_t i = 0; i < g_batches.size(); ++i)
        if (g_batches[i].id == g_openBatch && g_batches[i].total == 0) g_batches.erase(g_batches.begin() + long(i));
    g_openBatch = 0;
}

void fit(const Vehicle& v, uint32_t slot, uint32_t item, bool anyPart) {
    if (!game::exists(v)) return;
    // An older change to this slot is over: its check would put its part back over this one.
    for (size_t i = 0; i < g_pending.size();) {
        if (g_pending[i].slot != slot || g_pending[i].v != v) { ++i; continue; }
        const int batch = g_pending[i].batch;
        g_pending.erase(g_pending.begin() + long(i));
        finish(batch, false);
    }
    const int64_t cur = readSlot(v, slot);
    if (cur == int64_t(item)) return;
    rememberStock(v, slot, cur);
    if (cur > 0) nativeRemove(v, uint32_t(cur));
    bool added = false;
    if (item) {
        if (anyPart) added = gameAdd(v, item);
        if (!added) nativeFit(v, item);
    }
    util::log("mod shop: %s %s: %08llX -> %08X (%s)", slotName(slot).c_str(), item ? partName(item).c_str() : "off",
              (unsigned long long)(cur < 0 ? 0 : cur), item, added ? "the game's add" : item ? "fit native" : "removed");
    g_pending.push_back({v, slot, item, util::now() + 0.4, added || !item, g_openBatch});
    for (Batch& b : g_batches) if (b.id == g_openBatch) ++b.total;
}

int buildMenu() {
    if (g_root >= 0) return g_root;
    g_root = ui::create("Mod Shop", "vehicle_shop");
    g_groupPage = ui::create("Mod Shop", "vehicle_shop");
    g_choicePage = ui::create("Mod Shop", "vehicle_shop");
    for (int id : {g_root, g_groupPage, g_choicePage}) ui::get(id).remember = false;
    ui::get(g_root).rebuild = buildRoot;
    ui::get(g_groupPage).rebuild = buildGroup;
    ui::get(g_choicePage).rebuild = buildChoices;
    return g_root;
}

void tick(double now) {
    if (g_want.slot && now >= g_want.at) fitWanted();
    for (size_t i = 0; i < g_pending.size();) {
        Pending& p = g_pending[i];
        if (now < p.at) { ++i; continue; }
        if (!game::exists(p.v)) {
            finish(p.batch, false);
            g_pending.erase(g_pending.begin() + long(i));
            continue;
        }
        const int64_t got = readSlot(p.v, p.slot);
        const bool took = p.item ? got == int64_t(p.item) : got <= 0;
        if (!took && p.item && !p.added && gameAdd(p.v, p.item)) {  // the native refused it: the game's add, once
            util::log("mod shop: %s: %08X wasn't taken by the fit native (the slot holds %08llX): the game's add instead",
                      slotName(p.slot).c_str(), p.item, (unsigned long long)got);
            p.added = true;
            p.at = now + 0.4;
            ++i;
            continue;
        }
        if (!took) {
            util::log("mod shop: %s: %s (%08X) didn't show in its slot (it holds %08llX)", slotName(p.slot).c_str(),
                      partName(p.item).c_str(), p.item, (unsigned long long)got);
            if (!p.batch && !g_saidRefused) {
                g_saidRefused = true;  // once a session: the log has every one
                util::notify("The game didn't take %s on this vehicle (some parts and vehicles can't be changed)", partName(p.item).c_str());
            }
        }
        finish(p.batch, took);
        g_pending.erase(g_pending.begin() + long(i));
    }
}

}  // namespace vshop

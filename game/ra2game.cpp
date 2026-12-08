// Red Alert 2 Access, in-game part: a Syringe DLL loaded into gamemd next to Ares and Phobos.
// Speaks the game through NVDA and gives it keyboard play in the style of DoW Access:
// a scanner (Page Up / Page Down), orders on what it picks (Enter), build menus (Q W E R) and
// building placement on legal spots. Orders and production go through the game's own
// functions and network events, so nothing is done that a mouse click could not do.
#include <YRPP.h>
#include <Syringe.h>
#include <HouseClass.h>
#include <HouseTypeClass.h>
#include <TechnoClass.h>
#include <TechnoTypeClass.h>
#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <FootClass.h>
#include <UnitClass.h>
#include <UnitTypeClass.h>
#include <InfantryTypeClass.h>
#include <AircraftTypeClass.h>
#include <MapClass.h>
#include <DisplayClass.h>
#include <CellClass.h>
#include <TacticalClass.h>
#include <SidebarClass.h>
#include <FactoryClass.h>
#include <EventClass.h>
#include <MessageListClass.h>
#include <SuperClass.h>
#include <SuperWeaponTypeClass.h>
#include <Unsorted.h>
#include <OwnerDraw.h>
#include <StringTable.h>

#include <windows.h>
#include <sapi.h>
#include <string>
#include <vector>
#include <deque>
#include <mutex>
#include <functional>
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------- basics

static std::wstring modDir;          // game folder, with a trailing backslash
static std::mutex speechLock;
static HANDLE speechWake;
static std::wstring pendingSpeech;
static bool pendingInterrupt;

static std::string Utf8(const std::wstring& w)
{
	if (w.empty()) return {};
	int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string u(n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &u[0], n, nullptr, nullptr);
	return u;
}

static std::wstring Wide(const char* s)
{
	if (!s) return {};
	int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
	if (n <= 1) return {};
	std::wstring w(n - 1, L'\0');
	MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], n);
	return w;
}

static void Log(const std::string& line)
{
	static std::mutex logLock;
	std::lock_guard<std::mutex> guard(logLock);
	static bool fresh = true;
	std::wstring path = modDir + L"RA2AccessGame.log";
	HANDLE f = CreateFileW(path.c_str(), fresh ? GENERIC_WRITE : FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
		fresh ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	fresh = false;
	if (f == INVALID_HANDLE_VALUE) return;
	SYSTEMTIME t; GetLocalTime(&t);
	char stamp[32]; wsprintfA(stamp, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
	std::string s = stamp + line + "\r\n";
	DWORD written; WriteFile(f, s.data(), (DWORD)s.size(), &written, nullptr);
	CloseHandle(f);
}

static void Speak(const std::wstring& text, bool interrupt = true)
{
	if (text.empty()) return;
	{
		std::lock_guard<std::mutex> guard(speechLock);
		if (interrupt || pendingSpeech.empty()) { pendingSpeech = text; pendingInterrupt = interrupt; }
		else pendingSpeech += L". " + text;
	}
	SetEvent(speechWake);
}

static DWORD WINAPI SpeechWorker(void*)
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	HMODULE nvda = LoadLibraryW((modDir + L"nvdaControllerClient.dll").c_str());
	using SpeakFn = long(WINAPI*)(const wchar_t*);
	using VoidFn = long(WINAPI*)();
	auto speak = nvda ? (SpeakFn)GetProcAddress(nvda, "nvdaController_speakText") : nullptr;
	auto cancel = nvda ? (VoidFn)GetProcAddress(nvda, "nvdaController_cancelSpeech") : nullptr;
	auto running = nvda ? (VoidFn)GetProcAddress(nvda, "nvdaController_testIfRunning") : nullptr;
	ISpVoice* voice = nullptr;
	CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice);
	if (voice) voice->SetRate(3);
	Log(speak ? "NVDA client loaded" : "NVDA client missing, Windows voice only");
	for (;;)
	{
		WaitForSingleObject(speechWake, INFINITE);
		std::wstring text; bool interrupt;
		{
			std::lock_guard<std::mutex> guard(speechLock);
			text.swap(pendingSpeech);
			interrupt = pendingInterrupt;
		}
		if (text.empty()) continue;
		Log(std::string(interrupt ? "SPOKEN! " : "SPOKEN ") + Utf8(text));
		if (speak && (!running || running() == 0))
		{
			if (interrupt && cancel) cancel();
			if (speak(text.c_str()) == 0) continue;
		}
		if (voice) voice->Speak(text.c_str(), SPF_ASYNC | SPF_IS_NOT_XML | (interrupt ? SPF_PURGEBEFORESPEAK : 0), nullptr);
	}
}

static std::wstring Num(int v) { return std::to_wstring(v); }

static std::wstring Trim(std::wstring s)
{
	while (!s.empty() && iswspace(s.back())) s.pop_back();
	size_t a = 0; while (a < s.size() && iswspace(s[a])) a++;
	return s.substr(a);
}

// ---------------------------------------------------------------- names and places

static std::wstring TypeName(AbstractTypeClass* t)
{
	if (!t) return L"unknown";
	std::wstring n = t->UIName ? Trim(t->UIName) : L"";
	if (n.empty() || n.rfind(L"MISSING", 0) == 0) n = Wide(t->ID);
	return n;
}

static std::wstring ObjName(ObjectClass* o)
{
	if (!o) return L"nothing";
	auto t = o->GetTechnoType();
	if (t) return TypeName(t);
	return TypeName(o->GetType());
}

static CellStruct CellOf(ObjectClass* o)
{
	CoordStruct c = o->GetCoords();
	return CellStruct { (short)(c.X / 256), (short)(c.Y / 256) };
}

static CoordStruct CoordOf(CellStruct c)
{
	return CoordStruct { c.X * 256 + 128, c.Y * 256 + 128, 0 };
}

static int Dist(CellStruct a, CellStruct b)
{
	double dx = a.X - b.X, dy = a.Y - b.Y;
	return (int)std::lround(std::sqrt(dx * dx + dy * dy));
}

// Direction as seen on the screen: the map is isometric, so east is +X -Y and south is +X +Y.
static std::wstring Where(CellStruct to, CellStruct from)
{
	int dx = to.X - from.X, dy = to.Y - from.Y;
	int d = Dist(to, from);
	if (d == 0) return L"here";
	double east = dx - dy, south = dx + dy;
	double a = std::atan2(-south, east) * 180.0 / 3.14159265358979;
	if (a < 0) a += 360;
	static const wchar_t* names[] = { L"east", L"north east", L"north", L"north west", L"west", L"south west", L"south", L"south east" };
	int i = (int)std::floor((a + 22.5) / 45.0) % 8;
	return Num(d) + L" " + names[i];
}

static HouseClass* Me() { return HouseClass::CurrentPlayer; }

static bool Alive(ObjectClass* o)
{
	return o && o->IsAlive && o->IsOnMap && !o->InLimbo && o->Health > 0;
}

static bool CellVisible(CellStruct c)
{
	CoordStruct crd = CoordOf(c);
	if (MapClass::Instance.IsLocationShrouded(crd)) return false;
	if (MapClass::Instance.IsLocationFogged(crd)) return false;
	return true;
}

// What the player may know of: own and allied things always, others only in sight and not cloaked.
static bool Known(TechnoClass* t)
{
	auto me = Me();
	if (!t || !me) return false;
	if (t->Owner == me || me->IsAlliedWith(t->Owner)) return true;
	if (t->CloakState == CloakState::Cloaked || t->CloakState == CloakState::Cloaking) return false;
	if (t->WhatAmI() == AbstractType::Infantry && t->IsDisguised()) return false;
	return CellVisible(CellOf(t));
}

static bool IsNeutralHouse(HouseClass* h)
{
	if (!h) return true;
	if (h->Type && h->Type->MultiplayPassive) return true;
	return h == HouseClass::FindNeutral() || h == HouseClass::FindSpecial() || h == HouseClass::FindCivilianSide();
}

static std::wstring HealthText(ObjectClass* o, bool always)
{
	auto t = o->GetType();
	if (!t || t->Strength <= 0) return {};
	int pct = (int)std::lround(100.0 * o->Health / t->Strength);
	if (!always && pct >= 100) return {};
	return Num(pct) + L" percent";
}

static std::wstring Veterancy(TechnoClass* t)
{
	if (t->Veterancy.IsElite()) return L"elite";
	if (t->Veterancy.IsVeteran()) return L"veteran";
	return {};
}

static void Add(std::wstring& s, const std::wstring& part)
{
	if (part.empty()) return;
	if (!s.empty()) s += L", ";
	s += part;
}

// ---------------------------------------------------------------- reference point

static bool baseKnown;
static CellStruct baseCell;

static void FindBase()
{
	auto me = Me();
	if (baseKnown || !me) return;
	for (int i = 0; i < BuildingClass::Array.Count; i++)
	{
		auto b = BuildingClass::Array[i];
		if (Alive(b) && b->Owner == me && b->Type->ConstructionYard)
		{
			baseCell = CellOf(b);
			baseKnown = true;
			Log("base at " + std::to_string(baseCell.X) + "," + std::to_string(baseCell.Y));
			return;
		}
	}
}

// Distances and order start from the base; without one, from the selection or your first unit.
static CellStruct RefCell()
{
	FindBase();
	if (baseKnown) return baseCell;
	auto& sel = ObjectClass::CurrentObjects;
	if (sel.Count > 0 && sel[0]) return CellOf(sel[0]);
	auto me = Me();
	for (int i = 0; i < TechnoClass::Array.Count; i++)
	{
		auto t = TechnoClass::Array[i];
		if (Alive(t) && t->Owner == me) return CellOf(t);
	}
	return CellStruct { 0, 0 };
}

// ---------------------------------------------------------------- scanner

struct Item
{
	ObjectClass* obj = nullptr;
	CellStruct cell {};
	std::wstring name;
	std::wstring sub;
	int cells = 0; // resources: size of the field
	int value = 0; // resources: credits of ore in the field
	int dist = 0;
};

enum Cat { CatUnits, CatBuildings, CatEnemies, CatAllies, CatNeutral, CatResources, CatLandmarks, CatCount };
static const wchar_t* catNames[CatCount] = { L"Units", L"Buildings", L"Enemies", L"Allies", L"Neutral", L"Resources", L"Landmarks" };

static int curCat = CatUnits;
static int curSub = 0;                 // 0 = all
static std::vector<std::wstring> subs; // subcategory names, [0] = All
static std::vector<Item> items;        // the current subcategory's results
static int curItem = -1;
static ObjectClass* pickedObj;         // the scanner's pick, to keep it across refreshes
static CellStruct pickedCell;
static std::wstring pickedName;
static bool hasPick;

static void ScanObjects(int cat, std::vector<Item>& out)
{
	auto me = Me();
	if (!me) return;
	for (int i = 0; i < TechnoClass::Array.Count; i++)
	{
		auto t = TechnoClass::Array[i];
		if (!Alive(t) || !Known(t)) continue;
		bool mine = t->Owner == me;
		bool building = t->WhatAmI() == AbstractType::Building;
		bool neutral = !mine && IsNeutralHouse(t->Owner);
		bool allied = !mine && !neutral && me->IsAlliedWith(t->Owner);
		bool want = false;
		switch (cat)
		{
		case CatUnits: want = mine && !building; break;
		case CatBuildings: want = mine && building; break;
		case CatEnemies: want = !mine && !neutral && !allied; break;
		case CatAllies: want = allied; break;
		case CatNeutral: want = neutral; break;
		}
		if (!want) continue;
		// Aircraft parked in a pad and units inside a transport are not on the map as such.
		Item it;
		it.obj = t;
		it.cell = CellOf(t);
		it.name = ObjName(t);
		it.sub = (cat == CatEnemies) ? (building ? L"Buildings" : L"Units") : it.name;
		out.push_back(it);
	}
}

// Explored ore and gem cells: 1 ore, 2 gems.
static int OreKind(CellClass* c)
{
	if (c->OverlayTypeIndex < 0) return 0;
	int tib = c->GetContainedTiberiumIndex();
	if (tib < 0 || c->IsShrouded()) return 0;
	return (tib == 1 || tib == 3) ? 2 : 1;
}

static int BridgeKind(CellClass* c)
{
	return (c->ContainsBridge() && !c->IsShrouded()) ? 1 : 0;
}

// Groups touching cells of the same kind into one result at their middle.
static void ScanAreas(std::vector<Item>& out, int (*kindOf)(CellClass*), const wchar_t* const* names, int minCells)
{
	const int N = 512;
	static std::vector<unsigned char> seen;
	seen.assign(N * N, 0);
	auto& map = MapClass::Instance;
	std::vector<CellStruct> stack;
	for (short x = 0; x < N; x++)
		for (short y = 0; y < N; y++)
		{
			if (seen[x * N + y]) continue;
			seen[x * N + y] = 1;
			CellStruct c { x, y };
			auto cell = map.TryGetCellAt(c);
			if (!cell) continue;
			int kind = kindOf(cell);
			if (!kind) continue;
			long sx = 0, sy = 0; int count = 0, value = 0;
			stack.clear(); stack.push_back(c);
			CellStruct mid = c;
			while (!stack.empty())
			{
				CellStruct p = stack.back(); stack.pop_back();
				sx += p.X; sy += p.Y; count++;
				if (auto pc = map.TryGetCellAt(p)) value += pc->GetContainedTiberiumValue();
				for (int ox = -1; ox <= 1; ox++)
					for (int oy = -1; oy <= 1; oy++)
					{
						int nx = p.X + ox, ny = p.Y + oy;
						if (nx < 0 || ny < 0 || nx >= N || ny >= N || seen[nx * N + ny]) continue;
						CellStruct q { (short)nx, (short)ny };
						auto qc = map.TryGetCellAt(q);
						if (!qc || kindOf(qc) != kind) continue;
						seen[nx * N + ny] = 1;
						stack.push_back(q);
					}
			}
			if (count < minCells) continue;
			Item it;
			it.cell = CellStruct { (short)(sx / count), (short)(sy / count) };
			it.name = names[kind - 1];
			it.sub = it.name;
			it.cells = count;
			it.value = value;
			out.push_back(it);
		}
}

static void Collect(int cat, std::vector<Item>& out)
{
	out.clear();
	static const wchar_t* oreNames[] = { L"Ore field", L"Gem field" };
	static const wchar_t* bridgeNames[] = { L"Bridge" };
	if (cat == CatResources) ScanAreas(out, OreKind, oreNames, 2);
	else if (cat == CatLandmarks) ScanAreas(out, BridgeKind, bridgeNames, 1);
	else ScanObjects(cat, out);
	CellStruct ref = RefCell();
	for (auto& it : out) it.dist = Dist(it.cell, ref);
	std::stable_sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.dist < b.dist; });
}

// Rebuilds subcategories and results of the current category, keeping the pick if it is still there.
static void Refresh()
{
	std::vector<Item> all;
	Collect(curCat, all);
	std::wstring keepSub = (curSub > 0 && curSub < (int)subs.size()) ? subs[curSub] : L"";
	subs.assign(1, L"All");
	std::vector<std::pair<std::wstring, int>> counts;
	for (auto& it : all)
	{
		auto f = std::find_if(counts.begin(), counts.end(), [&](auto& p) { return p.first == it.sub; });
		if (f == counts.end()) counts.push_back({ it.sub, 1 }); else f->second++;
	}
	if (curCat == CatEnemies) std::sort(counts.begin(), counts.end(), [](auto& a, auto& b) { return a.first > b.first; }); // Units, Buildings
	else std::stable_sort(counts.begin(), counts.end(), [](auto& a, auto& b) { return a.second > b.second; });
	for (auto& p : counts) subs.push_back(p.first);
	curSub = 0;
	for (int i = 1; i < (int)subs.size(); i++) if (subs[i] == keepSub) curSub = i;
	items.clear();
	for (auto& it : all) if (curSub == 0 || it.sub == subs[curSub]) items.push_back(it);
	curItem = -1;
	for (int i = 0; i < (int)items.size(); i++)
	{
		if (hasPick && ((pickedObj && items[i].obj == pickedObj) || (!pickedObj && items[i].cell.X == pickedCell.X && items[i].cell.Y == pickedCell.Y)))
			curItem = i;
	}
}

static std::wstring ItemLine(const Item& it, int index, int count)
{
	std::wstring s = it.name;
	auto me = Me();
	if (it.obj)
	{
		auto t = static_cast<TechnoClass*>(it.obj);
		if (curCat == CatAllies && t->Owner) Add(s, Trim(t->Owner->UIName));
		if (t->WhatAmI() == AbstractType::Building)
		{
			auto b = static_cast<BuildingClass*>(t);
			if (b->Owner == me && b->Type->Powered && !b->HasPower) Add(s, L"no power");
			if (b->IsPrimaryFactory && b->Owner == me) Add(s, L"primary");
		}
		Add(s, HealthText(t, false));
		Add(s, Veterancy(t));
		if (t->IsSelected) Add(s, L"selected");
	}
	if (it.cells) Add(s, Num(it.cells) + L" cells");
	if (it.value) Add(s, Num(it.value) + L" credits");
	Add(s, Where(it.cell, RefCell()));
	Add(s, Num(index + 1) + L" of " + Num(count));
	return s;
}

static void SayItem()
{
	if (curItem < 0 || curItem >= (int)items.size()) return;
	auto& it = items[curItem];
	pickedObj = it.obj; pickedCell = it.cell; pickedName = it.name; hasPick = true;
	Speak(ItemLine(it, curItem, (int)items.size()));
}

static void SayCategory()
{
	std::wstring s = catNames[curCat];
	if (curSub > 0) s += L", " + subs[curSub];
	if (items.empty()) { Speak(s + (curCat == CatEnemies ? L", none in sight" : L", none")); return; }
	curItem = 0;
	auto& it = items[0];
	pickedObj = it.obj; pickedCell = it.cell; pickedName = it.name; hasPick = true;
	Speak(s + L", " + Num((int)items.size()) + L". " + ItemLine(it, 0, (int)items.size()));
}

static void NextCategory(int dir)
{
	for (int n = 0; n < CatCount; n++)
	{
		curCat = (curCat + dir + CatCount) % CatCount;
		curSub = 0; hasPick = false;
		Refresh();
		if (!items.empty() || curCat == CatEnemies) break;
	}
	SayCategory();
}

static void NextSub(int dir)
{
	Refresh();
	if (subs.size() <= 1) { SayCategory(); return; }
	curSub = (curSub + dir + (int)subs.size()) % (int)subs.size();
	hasPick = false;
	Refresh();
	SayCategory();
}

static void NextItem(int dir)
{
	Refresh();
	if (items.empty()) { SayCategory(); return; }
	if (curItem < 0) curItem = dir > 0 ? 0 : (int)items.size() - 1;
	else curItem = (curItem + dir + (int)items.size()) % (int)items.size();
	SayItem();
}

// The pick, if it is still valid and known.
static bool Pick(Item& out)
{
	if (!hasPick) return false;
	if (pickedObj)
	{
		bool found = false;
		for (int i = 0; i < TechnoClass::Array.Count; i++) if (TechnoClass::Array[i] == pickedObj) { found = true; break; }
		if (!found || !Alive(pickedObj) || !Known(static_cast<TechnoClass*>(pickedObj))) { hasPick = false; Speak(L"It is gone from sight"); return false; }
		out.obj = pickedObj; out.cell = CellOf(pickedObj); out.name = ObjName(pickedObj);
		return true;
	}
	out.obj = nullptr; out.cell = pickedCell;
	out.name = pickedName.empty() ? L"place" : pickedName;
	return true;
}

static void CameraTo(CellStruct c)
{
	CoordStruct crd = CoordOf(c);
	auto cell = MapClass::Instance.TryGetCellAt(c);
	if (cell) crd = cell->GetCoordsWithBridge();
	TacticalClass::Instance->SetTacticalPosition(&crd);
}

// ---------------------------------------------------------------- map cursor (Ctrl+arrows)

static const wchar_t* LandName(LandType t)
{
	switch (t)
	{
	case LandType::Road: return L"road";
	case LandType::Water: return L"water";
	case LandType::Rock: return L"rock";
	case LandType::Wall: return L"wall";
	case LandType::Beach: return L"beach";
	case LandType::Rough: return L"rough ground";
	case LandType::Ice: return L"ice";
	case LandType::Railroad: return L"railroad";
	case LandType::Tunnel: return L"tunnel";
	case LandType::Weeds: return L"weeds";
	default: return L"clear";
	}
}

static std::wstring OwnerTag(TechnoClass* t)
{
	auto me = Me();
	if (t->Owner == me) return L"yours";
	if (IsNeutralHouse(t->Owner)) return L"neutral";
	if (me->IsAlliedWith(t->Owner)) return L"allied";
	return L"enemy";
}

// What is known to be on a cell; the first thing found is returned too.
static std::wstring CellText(CellStruct c, ObjectClass** found)
{
	*found = nullptr;
	auto cell = MapClass::Instance.TryGetCellAt(c);
	if (!cell) return L"off the map";
	if (cell->IsShrouded()) return L"unexplored";
	std::wstring s;
	for (int i = 0; i < TechnoClass::Array.Count; i++)
	{
		auto t = TechnoClass::Array[i];
		if (!Alive(t) || !Known(t)) continue;
		bool here = false;
		if (t->WhatAmI() == AbstractType::Building)
		{
			auto b = static_cast<BuildingClass*>(t);
			CellStruct tl = CellOf(b);
			// a building covers its foundation; its coordinates are its middle
			int w = b->Type->GetFoundationWidth(), h = b->Type->GetFoundationHeight(false);
			CellStruct top { (short)(tl.X - w / 2), (short)(tl.Y - h / 2) };
			here = c.X >= top.X && c.X < top.X + w && c.Y >= top.Y && c.Y < top.Y + h;
		}
		else
		{
			CellStruct u = CellOf(t);
			here = u.X == c.X && u.Y == c.Y;
		}
		if (!here) continue;
		if (!*found) *found = t;
		Add(s, ObjName(t) + L" " + OwnerTag(t));
	}
	if (cell->ContainsBridge()) Add(s, L"bridge");
	int ore = OreKind(cell);
	if (ore) Add(s, ore == 2 ? L"gems" : L"ore");
	else Add(s, LandName(cell->LandType));
	if (MapClass::Instance.IsLocationFogged(CoordOf(c))) Add(s, L"in the fog");
	return s;
}

static void MoveCursor(int right, int down, int steps)
{
	CellStruct c;
	if (hasPick) c = (pickedObj && Alive(pickedObj)) ? CellOf(pickedObj) : pickedCell;
	else c = RefCell();
	CellStruct n { (short)(c.X + (right + down) * steps), (short)(c.Y + (down - right) * steps) };
	if (!MapClass::Instance.TryGetCellAt(n)) { Speak(L"Edge of the map"); return; }
	ObjectClass* found = nullptr;
	std::wstring text = CellText(n, &found);
	pickedObj = found;
	pickedCell = n;
	pickedName = found ? ObjName(found) : L"this place";
	hasPick = true;
	curItem = -1;
	Speak(text + L", " + Where(n, RefCell()));
}

// ---------------------------------------------------------------- selection

static std::vector<ObjectClass*> lastSel;
static DWORD selChangedAt;
static bool selPending;

static std::wstring SelectionText()
{
	auto& sel = ObjectClass::CurrentObjects;
	if (sel.Count == 0) return L"Nothing selected";
	if (sel.Count == 1)
	{
		auto o = sel[0];
		std::wstring s = ObjName(o);
		if (auto t = generic_cast<TechnoClass*>(o))
		{
			Add(s, HealthText(t, false));
			Add(s, Veterancy(t));
			if (t->Passengers.NumPassengers > 0) Add(s, Num(t->Passengers.NumPassengers) + L" inside");
		}
		return s;
	}
	std::vector<std::pair<std::wstring, int>> kinds;
	for (int i = 0; i < sel.Count; i++)
	{
		std::wstring n = ObjName(sel[i]);
		auto f = std::find_if(kinds.begin(), kinds.end(), [&](auto& p) { return p.first == n; });
		if (f == kinds.end()) kinds.push_back({ n, 1 }); else f->second++;
	}
	if (kinds.size() == 1) return Num(sel.Count) + L" " + kinds[0].first;
	std::wstring s = Num(sel.Count) + L" selected";
	for (auto& k : kinds) Add(s, k.second > 1 ? Num(k.second) + L" " + k.first : k.first);
	return s;
}

static void WatchSelection(DWORD now)
{
	auto& sel = ObjectClass::CurrentObjects;
	std::vector<ObjectClass*> cur(sel.Items, sel.Items + sel.Count);
	if (cur != lastSel)
	{
		bool emptied = cur.empty();
		lastSel = cur;
		if (!emptied) { selPending = true; selChangedAt = now; }
		else selPending = false;
	}
	// wait a moment so a drag box or a group key is said once
	if (selPending && now - selChangedAt > 60)
	{
		selPending = false;
		Speak(SelectionText());
	}
}

static void SelectOnly(ObjectClass* o, bool add)
{
	auto& sel = ObjectClass::CurrentObjects;
	if (!add)
	{
		for (int guard = 0; sel.Count > 0 && guard < 500; guard++)
		{
			int before = sel.Count;
			sel[sel.Count - 1]->Deselect();
			if (sel.Count == before) break;
		}
	}
	o->Select();
}

// ---------------------------------------------------------------- orders

static std::wstring ActionName(Action a)
{
	switch (a)
	{
	case Action::Move: return L"Move";
	case Action::NoMove: return L"Can't move there";
	case Action::Enter: return L"Enter";
	case Action::Self_Deploy: return L"Deploy";
	case Action::Attack: return L"Attack";
	case Action::Harvest: return L"Harvest";
	case Action::Select: return L"Select";
	case Action::ToggleSelect: return L"Add to selection";
	case Action::Capture: return L"Capture";
	case Action::Repair: return L"Repair";
	case Action::Sabotage: return L"Sabotage";
	case Action::GuardArea: return L"Guard area";
	case Action::Heal: return L"Heal";
	case Action::Damage: return L"Damage";
	case Action::GRepair: return L"Go in and repair";
	case Action::NoEnter: return L"Can't enter";
	case Action::EnterTunnel: return L"Enter tunnel";
	case Action::IvanBomb: return L"Plant bomb";
	case Action::Detonate: return L"Detonate";
	case Action::DisarmBomb: return L"Disarm bomb";
	default: return L"Action " + Num((int)a);
	}
}

static bool Usable(Action a)
{
	return a != Action::None && a != Action::NoMove && a != Action::NoEnter && a != Action::NoDeploy && a != Action::NoGRepair
		&& a != Action::NoRepair && a != Action::NoSell && a != Action::NoIvanBomb && a != Action::NoEnterTunnel && a != Action::NoTogglePower
		&& a != Action::Select && a != Action::ToggleSelect;
}

static std::vector<TechnoClass*> MySelected()
{
	std::vector<TechnoClass*> v;
	auto me = Me();
	auto& sel = ObjectClass::CurrentObjects;
	for (int i = 0; i < sel.Count; i++)
	{
		auto t = generic_cast<TechnoClass*>(sel[i]);
		if (t && t->Owner == me && Alive(t)) v.push_back(t);
	}
	return v;
}

// What the selection's left click on the target would do, from the first unit that can do something.
static Action DefaultAction(ObjectClass* target, CellStruct cell)
{
	for (auto t : MySelected())
	{
		Action a = target ? t->MouseOverObject(target, false) : t->MouseOverCell(&cell, false, false);
		if (Usable(a)) return a;
	}
	return Action::None;
}

// Gives each selected unit its own left click order on the target, as the game does.
static int Order(ObjectClass* target, CellStruct cell, Action forced)
{
	int n = 0;
	for (auto t : MySelected())
	{
		Action a = forced;
		if (a == Action::None) a = target ? t->MouseOverObject(target, false) : t->MouseOverCell(&cell, false, false);
		if (!Usable(a)) continue;
		CellStruct c = cell;
		bool ok = target ? t->ObjectClickedAction(a, target, false) : t->CellClickedAction(a, &c, &c, false);
		if (ok) n++;
	}
	return n;
}

// ---------------------------------------------------------------- menus

enum class Mode { None, Action, Build, Place };
static Mode mode = Mode::None;

struct Entry
{
	std::wstring text;
	std::function<void()> act;
};
static std::vector<Entry> menu;
static int menuIndex;
static std::wstring menuTitle;

static void SayEntry(bool withTitle)
{
	if (menu.empty()) { Speak(menuTitle + L", empty"); return; }
	std::wstring s = withTitle ? menuTitle + L". " : L"";
	s += menu[menuIndex].text + L", " + Num(menuIndex + 1) + L" of " + Num((int)menu.size());
	Speak(s);
}

static void CloseMenu(const wchar_t* say)
{
	mode = Mode::None;
	menu.clear();
	if (say) Speak(say);
}

static void OpenActionMenu()
{
	Item it;
	if (!Pick(it)) { if (!hasPick) Speak(L"Pick something with Page Down first"); return; }
	auto me = Me();
	menu.clear();
	menuIndex = 0;
	menuTitle = it.name;
	ObjectClass* obj = it.obj;
	CellStruct cell = it.cell;
	auto t = generic_cast<TechnoClass*>(obj);
	bool mine = t && t->Owner == me;
	auto sel = MySelected();

	if (!sel.empty() && !(sel.size() == 1 && sel[0] == obj))
	{
		Action a = DefaultAction(obj, cell);
		if (Usable(a))
		{
			std::wstring name = ActionName(a);
			if (a == Action::Capture && obj && obj->WhatAmI() == AbstractType::Building && static_cast<BuildingClass*>(obj)->Type->CanBeOccupied)
				name = L"Occupy";
			menu.push_back({ name + L", with the selection", [obj, cell, name]() {
				int n = Order(obj, cell, Action::None);
				Speak(n ? name + L", " + Num(n) + (n == 1 ? L" unit" : L" units") : L"Not possible there");
			} });
		}
		// the game's Ctrl+click: fire on something a click would not attack (neutral things, own buildings)
		if (obj && a != Action::Attack && !(t && t->Owner == me && t->WhatAmI() != AbstractType::Building))
		{
			bool canFire = false;
			for (auto s : sel) if (s->GetTechnoType() && s->GetTechnoType()->GetWeapon(0)->WeaponType) { canFire = true; break; }
			if (canFire)
				menu.push_back({ L"Force attack", [obj, cell]() {
					int n = Order(obj, cell, Action::Attack);
					Speak(n ? L"Attack, " + Num(n) + (n == 1 ? L" unit" : L" units") : L"Can't attack it");
				} });
		}
		if (obj && a != Action::Move)
		{
			Action m = DefaultAction(nullptr, cell);
			if (m == Action::Move)
				menu.push_back({ L"Move there", [cell]() {
					int n = Order(nullptr, cell, Action::None);
					Speak(n ? L"Moving, " + Num(n) : L"Not possible there");
				} });
		}
	}
	if (mine)
	{
		menu.push_back({ L"Select it", [obj]() { SelectOnly(obj, false); } });
		if (!sel.empty() && !obj->IsSelected) menu.push_back({ L"Add it to the selection", [obj]() { SelectOnly(obj, true); } });
		if (t->WhatAmI() != AbstractType::Building)
		{
			auto type = t->GetTechnoType();
			int same = 0;
			for (int i = 0; i < TechnoClass::Array.Count; i++)
			{
				auto o = TechnoClass::Array[i];
				if (Alive(o) && o->Owner == me && o->GetTechnoType() == type) same++;
			}
			if (same > 1)
				menu.push_back({ L"Select all " + Num(same) + L" " + ObjName(t), [type, me]() {
					bool first = true;
					for (int i = 0; i < TechnoClass::Array.Count; i++)
					{
						auto o = TechnoClass::Array[i];
						if (Alive(o) && o->Owner == me && o->GetTechnoType() == type) { SelectOnly(o, !first); first = false; }
					}
				} });
		}
		if (t->WhatAmI() != AbstractType::Building)
		{
			// the game only offers deploying to a selected unit, so check the type as well
			Action d = t->MouseOverObject(t, false);
			auto type = t->GetTechnoType();
			bool deployer = type->DeploysInto != nullptr
				|| (t->WhatAmI() == AbstractType::Unit && static_cast<UnitTypeClass*>(type)->IsSimpleDeployer)
				|| (t->WhatAmI() == AbstractType::Infantry && static_cast<InfantryTypeClass*>(type)->Deployer);
			if (d == Action::Self_Deploy || deployer)
				menu.push_back({ L"Deploy it", [t]() {
					if (!Alive(t)) { Speak(L"It is gone"); return; }
					if (!t->IsSelected) SelectOnly(t, false);
					t->ObjectClickedAction(Action::Self_Deploy, t, false);
					Speak(L"Deploying");
				} });
		}
	}
	if (mine && t->WhatAmI() == AbstractType::Building)
	{
		// the sidebar's repair and sell buttons, and the double click that makes a factory primary
		auto b = static_cast<BuildingClass*>(t);
		int idx = me->ArrayIndex;
		auto send = [b, idx](EventType e)
		{
			// YRpp's target event constructor is ambiguous with another overload: call it directly
			TargetClass tc(b);
			alignas(4) char mem[sizeof(EventClass)];
			auto ctor = reinterpret_cast<void(__thiscall*)(void*, int, EventType, int, int)>(0x4C65E0);
			ctor(mem, idx, e, tc.m_ID, (int)tc.m_RTTI);
			EventClass::OutList.Add(*reinterpret_cast<EventClass*>(mem));
		};
		if (b->Health < b->Type->Strength)
		{
			bool on = b->IsBeingRepaired;
			menu.push_back({ on ? L"Stop repairing" : L"Repair it", [b, send, on]() {
				if (!Alive(b)) { Speak(L"It is gone"); return; }
				send(EventType::Repair);
				Speak(on ? L"Repair stopped" : L"Repairing");
			} });
		}
		if (b->Type->Factory != AbstractType::None && !b->IsPrimaryFactory)
			menu.push_back({ L"Make it the primary factory", [b, send]() {
				if (!Alive(b)) { Speak(L"It is gone"); return; }
				send(EventType::Primary);
				Speak(L"Primary");
			} });
		if (!b->Type->Unsellable)
			menu.push_back({ L"Sell it for " + Num(b->GetRefund()) + L" credits", [b, send]() {
				if (!Alive(b)) { Speak(L"It is gone"); return; }
				send(EventType::Sell);
				Speak(L"Selling " + ObjName(b));
			} });
	}
	menu.push_back({ L"Camera to it", [cell]() { CameraTo(cell); Speak(L"Camera moved"); } });
	if (sel.empty() && !mine) menuTitle += L", nothing selected";
	mode = Mode::Action;
	SayEntry(true);
}

// ---------------------------------------------------------------- build menus (the sidebar tabs)

static int buildTab;
static const wchar_t* tabNames[4] = { L"Buildings", L"Defenses", L"Infantry", L"Vehicles" };
struct BuildKey { AbstractType type; int index; };
static std::vector<BuildKey> buildItems;
static BuildingTypeClass* placing;
static std::vector<CellStruct> spots;
static int spotIndex;
static DWORD recheckAt;
static BuildKey recheckItem;

// The type a sidebar cameo stands for, read straight from the type lists.
static TechnoTypeClass* TypeByIndex(AbstractType type, int index)
{
	if (index < 0) return nullptr;
	switch (type)
	{
	case AbstractType::BuildingType: case AbstractType::Building:
		return index < BuildingTypeClass::Array.Count ? BuildingTypeClass::Array[index] : nullptr;
	case AbstractType::InfantryType: case AbstractType::Infantry:
		return index < InfantryTypeClass::Array.Count ? InfantryTypeClass::Array[index] : nullptr;
	case AbstractType::UnitType: case AbstractType::Unit:
		return index < UnitTypeClass::Array.Count ? UnitTypeClass::Array[index] : nullptr;
	case AbstractType::AircraftType: case AbstractType::Aircraft:
		return index < AircraftTypeClass::Array.Count ? AircraftTypeClass::Array[index] : nullptr;
	default: return nullptr;
	}
}

// The factory that builds this kind of thing for you (Ares keeps the sidebar's cameo list
// elsewhere, so production is read from your factories, not from the sidebar).
static FactoryClass* FactoryOf(TechnoTypeClass* t)
{
	auto me = Me();
	if (!t || !me) return nullptr;
	BuildCat cat = BuildCat::DontCare;
	if (t->WhatAmI() == AbstractType::BuildingType) cat = static_cast<BuildingTypeClass*>(t)->BuildCat;
	return me->GetPrimaryFactory(t->WhatAmI(), t->Naval, cat);
}

// The sidebar tab a type goes in, as the game decides it.
static int TabOf(TechnoTypeClass* t)
{
	return SidebarClass::GetObjectTabIdx(t->WhatAmI(), t->GetArrayIndex(), 0);
}

// What you can build in a tab: what the game's CanBuild allows, in the sidebar's order.
static void ListBuildable(int tab, std::vector<BuildKey>& out)
{
	out.clear();
	auto me = Me();
	if (!me) return;
	auto consider = [&](TechnoTypeClass* t)
	{
		if (!t || TabOf(t) != tab) return;
		if (me->CanBuild(t, false, true) == CanBuildResult::Unbuildable) return;
		out.push_back({ t->WhatAmI(), t->GetArrayIndex() });
	};
	for (int i = 0; i < BuildingTypeClass::Array.Count; i++) consider(BuildingTypeClass::Array[i]);
	for (int i = 0; i < InfantryTypeClass::Array.Count; i++) consider(InfantryTypeClass::Array[i]);
	for (int i = 0; i < UnitTypeClass::Array.Count; i++) consider(UnitTypeClass::Array[i]);
	for (int i = 0; i < AircraftTypeClass::Array.Count; i++) consider(AircraftTypeClass::Array[i]);
	std::stable_sort(out.begin(), out.end(), [](const BuildKey& a, const BuildKey& b)
	{
		return BuildType::SortsBefore(a.type, a.index, b.type, b.index);
	});
}

static std::wstring BuildLine(const BuildKey& k, bool position)
{
	auto me = Me();
	auto t = TypeByIndex(k.type, k.index);
	std::wstring s = TypeName(t);
	if (t)
	{
		FactoryClass* f = FactoryOf(t);
		bool current = f && f->Object && f->Object->GetTechnoType() == t;
		if (current)
		{
			if (f->IsDone()) Add(s, k.type == AbstractType::BuildingType ? L"ready to place" : L"ready");
			else
			{
				Add(s, Num(f->GetProgress() * 100 / 54) + L" percent");
				if (f->OnHold) Add(s, L"on hold");
			}
		}
		else Add(s, Num(t->GetActualCost(me)) + L" credits");
		int queued = f ? f->CountTotal(t) - (current ? 1 : 0) : 0;
		if (queued > 0) Add(s, Num(queued) + L" queued");
		// a building can only be built while its factory is free
		if (!current && f && f->Object && k.type == AbstractType::BuildingType)
			Add(s, L"busy with " + ObjName(f->Object));
		else if (me->CanBuild(t, false, true) == CanBuildResult::TemporarilyUnbuildable)
			Add(s, L"unavailable");
	}
	if (position)
	{
		int i = (int)(std::find_if(buildItems.begin(), buildItems.end(), [&](auto& b) { return b.type == k.type && b.index == k.index; }) - buildItems.begin());
		Add(s, Num(i + 1) + L" of " + Num((int)buildItems.size()));
	}
	return s;
}

static void LoadBuildItems()
{
	BuildKey keep = (menuIndex >= 0 && menuIndex < (int)buildItems.size()) ? buildItems[menuIndex] : BuildKey { AbstractType::None, -1 };
	ListBuildable(buildTab, buildItems);
	menuIndex = 0;
	for (int i = 0; i < (int)buildItems.size(); i++) if (buildItems[i].type == keep.type && buildItems[i].index == keep.index) menuIndex = i;
}

static void SayBuild(bool title)
{
	std::wstring s = title ? std::wstring(tabNames[buildTab]) + L". " : L"";
	if (buildItems.empty()) { Speak(s + L"nothing to build"); return; }
	Speak(s + BuildLine(buildItems[menuIndex], true));
}

static void OpenBuild(int tab)
{
	buildTab = tab;
	menuIndex = 0;
	buildItems.clear();
	LoadBuildItems();
	mode = Mode::Build;
	SayBuild(true);
}

static void FindSpots(BuildingTypeClass* bt)
{
	spots.clear();
	auto me = Me();
	// around each of your buildings, nearest to the base first
	CellStruct ref = RefCell();
	std::vector<CellStruct> cands;
	const int R = 14;
	std::vector<CellStruct> centers;
	for (int i = 0; i < BuildingClass::Array.Count; i++)
	{
		auto b = BuildingClass::Array[i];
		if (Alive(b) && b->Owner == me) centers.push_back(CellOf(b));
	}
	if (centers.empty()) centers.push_back(ref);
	std::vector<unsigned char> tried(512 * 512, 0);
	auto& display = DisplayClass::Instance;
	for (auto& ctr : centers)
		for (int dx = -R; dx <= R; dx++)
			for (int dy = -R; dy <= R; dy++)
			{
				int x = ctr.X + dx, y = ctr.Y + dy;
				if (x < 1 || y < 1 || x >= 511 || y >= 511 || tried[x * 512 + y]) continue;
				tried[x * 512 + y] = 1;
				CellStruct c { (short)x, (short)y };
				if (!MapClass::Instance.TryGetCellAt(c)) continue;
				if (!bt->CanPlaceHere(&c, me)) continue;
				if (!display.PassesProximityCheck(bt, me->ArrayIndex, bt->FoundationData, &c)) continue;
				cands.push_back(c);
			}
	std::stable_sort(cands.begin(), cands.end(), [&](CellStruct a, CellStruct b) { return Dist(a, ref) < Dist(b, ref); });
	int w = std::max<int>(1, bt->GetFoundationWidth()), h = std::max<int>(1, bt->GetFoundationHeight(false));
	for (auto& c : cands)
	{
		bool overlaps = false;
		for (auto& s : spots)
			if (std::abs(s.X - c.X) < w && std::abs(s.Y - c.Y) < h) { overlaps = true; break; }
		if (!overlaps) spots.push_back(c);
		if (spots.size() >= 40) break;
	}
}

static CellStruct SpotCenter(CellStruct topLeft)
{
	int w = std::max<int>(1, placing->GetFoundationWidth()), h = std::max<int>(1, placing->GetFoundationHeight(false));
	return CellStruct { (short)(topLeft.X + w / 2), (short)(topLeft.Y + h / 2) };
}

static void SaySpot(bool title)
{
	std::wstring s = title ? L"Place " + TypeName(placing) + L". " : L"";
	if (spots.empty()) { Speak(s + L"No room near your buildings"); return; }
	CellStruct c = SpotCenter(spots[spotIndex]);
	CameraTo(c);
	s += L"Spot " + Num(spotIndex + 1) + L" of " + Num((int)spots.size()) + L", " + Where(c, RefCell());
	Speak(s);
}

static void BuildEnter(int count = 1)
{
	if (buildItems.empty()) return;
	auto me = Me();
	BuildKey k = buildItems[menuIndex];
	auto t = TypeByIndex(k.type, k.index);
	if (!t) return;
	FactoryClass* f = FactoryOf(t);
	bool current = f && f->Object && f->Object->GetTechnoType() == t;
	bool building = k.type == AbstractType::BuildingType;
	if (current && f->IsDone() && building)
	{
		placing = static_cast<BuildingTypeClass*>(t);
		FindSpots(placing);
		spotIndex = 0;
		mode = Mode::Place;
		SaySpot(true);
		return;
	}
	if (building && f && f->Object && !current) { Speak(L"Busy with " + ObjName(f->Object) + (f->IsDone() ? L", place it first" : L"")); return; }
	if (current && f->IsDone()) { Speak(TypeName(t) + L" is ready and waits for room to come out"); return; }
	CanBuildResult can = me->CanBuild(t, false, false);
	if (can == CanBuildResult::Unbuildable) { Speak(L"Can't build " + TypeName(t)); return; }
	if (can == CanBuildResult::TemporarilyUnbuildable && !(current && f->OnHold)) { Speak(TypeName(t) + L" unavailable now"); return; }
	// buildings build one at a time; units queue, as with Shift+click on the sidebar
	if (building) count = 1;
	for (int i = 0; i < count; i++)
		EventClass::OutList.Add(EventClass(me->ArrayIndex, EventType::Produce, (int)k.type, k.index, t->Naval));
	if (count > 1) Speak(Num(count) + L" " + TypeName(t) + L" added");
	else if (current && f->OnHold) Speak(TypeName(t) + L", resumed");
	else if (f && f->Object) Speak(TypeName(t) + L", added to the queue");
	else Speak(TypeName(t) + L", started");
	recheckItem = k; recheckAt = GetTickCount() + 400;
}

// Backspace: like a right click on the cameo. Holds what is being built, then cancels it;
// with more queued, takes one off the queue.
static void BuildBack()
{
	if (buildItems.empty()) return;
	auto me = Me();
	BuildKey k = buildItems[menuIndex];
	auto t = TypeByIndex(k.type, k.index);
	FactoryClass* f = FactoryOf(t);
	int total = f ? f->CountTotal(t) : 0;
	if (!t || total <= 0) { Speak(L"Not being built"); return; }
	bool current = f->Object && f->Object->GetTechnoType() == t;
	if (current && total == 1 && !f->OnHold && !f->IsDone())
	{
		EventClass::OutList.Add(EventClass(me->ArrayIndex, EventType::Suspend, (int)k.type, k.index, t->Naval));
		Speak(TypeName(t) + L", on hold");
	}
	else
	{
		EventClass::OutList.Add(EventClass(me->ArrayIndex, EventType::Abandon, (int)k.type, k.index, t->Naval));
		Speak(total > 1 ? TypeName(t) + L", one taken off, " + Num(total - 1) + L" left" : TypeName(t) + L", cancelled");
	}
	recheckItem = k; recheckAt = GetTickCount() + 400;
}

static void PlaceHere()
{
	auto me = Me();
	if (spots.empty() || !placing) return;
	CellStruct c = spots[spotIndex];
	if (!placing->CanPlaceHere(&c, me) || !DisplayClass::Instance.PassesProximityCheck(placing, me->ArrayIndex, placing->FoundationData, &c))
	{
		Speak(L"That spot is taken now");
		FindSpots(placing); spotIndex = 0; SaySpot(false);
		return;
	}
	EventClass::OutList.Add(EventClass(me->ArrayIndex, EventType::Place, AbstractType::Building, placing->GetArrayIndex(), placing->Naval, c));
	Speak(TypeName(placing) + L" placed");
	placing = nullptr;
	mode = Mode::Build;
}

// ---------------------------------------------------------------- information

static void SayInfo(ObjectClass* o)
{
	auto t = generic_cast<TechnoClass*>(o);
	if (!t) { Item it; if (Pick(it) && !it.obj) Speak(ItemLine(items[curItem], curItem, (int)items.size())); return; }
	std::wstring s = ObjName(t);
	auto me = Me();
	if (t->Owner && t->Owner != me) Add(s, Trim(t->Owner->UIName));
	auto type = t->GetTechnoType();
	if (type) Add(s, L"health " + Num(t->Health) + L" of " + Num(type->Strength));
	Add(s, Veterancy(t));
	if (t->Passengers.NumPassengers > 0) Add(s, Num(t->Passengers.NumPassengers) + L" passengers");
	if (type && type->Ammo > 0 && t->Ammo >= 0) Add(s, L"ammo " + Num(t->Ammo) + L" of " + Num(type->Ammo));
	if (type && type->Storage > 0 && t->WhatAmI() != AbstractType::Building)
	{
		int pct = (int)(t->Tiberium.GetTotalAmount() * 100 / type->Storage);
		Add(s, L"ore load " + Num(pct) + L" percent, " + Num(t->Tiberium.GetTotalValue()) + L" credits");
	}
	if (t->WhatAmI() == AbstractType::Building)
	{
		auto b = static_cast<BuildingClass*>(t);
		if (b->Type->PowerBonus > 0) Add(s, L"gives " + Num(b->Type->PowerBonus) + L" power");
		if (b->Type->PowerDrain > 0) Add(s, L"uses " + Num(b->Type->PowerDrain) + L" power");
	}
	if (type && t->Owner == me) Add(s, L"cost " + Num(type->GetActualCost(me)));
	Speak(s);
}

// Ore brought in: HarvestedCredits sampled every 5 seconds, kept for a minute.
static std::deque<std::pair<DWORD, int>> harvestSamples;
static DWORD harvestSampleAt;

static void SampleHarvest(DWORD now)
{
	auto me = Me();
	if (!me || now - harvestSampleAt < 5000) return;
	harvestSampleAt = now;
	harvestSamples.push_back({ now, me->HarvestedCredits });
	while (harvestSamples.size() > 1 && now - harvestSamples[1].first >= 60000) harvestSamples.pop_front();
}

// Credits of ore per minute, from what was sampled (at least 20 seconds of it).
static int IncomePerMinute(bool& known)
{
	known = false;
	auto me = Me();
	if (!me || harvestSamples.empty()) return 0;
	DWORD span = GetTickCount() - harvestSamples.front().first;
	if (span < 20000) return 0;
	known = true;
	return (int)((long long)(me->HarvestedCredits - harvestSamples.front().second) * 60000 / span);
}

static void SayMoney()
{
	auto me = Me();
	if (!me) return;
	std::wstring s = Num(me->Available_Money()) + L" credits";
	s += L", power " + Num(me->PowerOutput) + L", used " + Num(me->PowerDrain);
	if (me->PowerDrain > me->PowerOutput) s += L", low power";
	bool known;
	int income = IncomePerMinute(known);
	if (known) s += L", ore income " + Num(income) + L" a minute";
	if (me->TotalStorage > 0)
	{
		int pct = (int)(me->GetStoragePercentage() * 100);
		if (pct >= 75) s += L", ore storage " + Num(pct) + L" percent full";
	}
	Speak(s);
}

static bool IsHarvester(TechnoClass* t)
{
	if (!t || t->WhatAmI() != AbstractType::Unit) return false;
	auto ut = static_cast<UnitClass*>(t)->Type;
	return ut && ut->Harvester;
}

static const wchar_t* HarvesterState(TechnoClass* t)
{
	auto type = t->GetTechnoType();
	bool full = type && type->Storage > 0 && t->Tiberium.GetTotalAmount() >= type->Storage - 0.01f;
	switch (t->GetCurrentMission())
	{
	case Mission::Harvest: return full ? L"returning" : L"harvesting";
	case Mission::Enter: case Mission::Unload: case Mission::Return: return L"unloading";
	case Mission::Move: case Mission::QMove: return L"moving";
	case Mission::Guard: case Mission::Area_Guard: case Mission::Sleep: case Mission::Stop: return L"idle";
	default: return L"busy";
	}
}

// Ctrl+O: each harvester, its load and what it does, and the ore you know of.
static void SayHarvesters()
{
	auto me = Me();
	std::wstring s;
	int n = 0;
	for (int i = 0; i < TechnoClass::Array.Count; i++)
	{
		auto t = TechnoClass::Array[i];
		if (!Alive(t) || t->Owner != me || !IsHarvester(t)) continue;
		n++;
		auto type = t->GetTechnoType();
		std::wstring h = ObjName(t) + L" " + HarvesterState(t);
		if (type->Storage > 0) Add(h, Num((int)(t->Tiberium.GetTotalAmount() * 100 / type->Storage)) + L" percent full");
		Add(h, Where(CellOf(t), RefCell()));
		s += (s.empty() ? L"" : L". ") + h;
	}
	std::wstring head = n == 0 ? L"No harvesters" : Num(n) + (n == 1 ? L" harvester" : L" harvesters");
	std::vector<Item> fields;
	Collect(CatResources, fields);
	int total = 0;
	for (auto& f : fields) total += f.value;
	std::wstring ore = fields.empty() ? L"no ore found yet" : Num((int)fields.size()) + (fields.size() == 1 ? L" ore field, " : L" ore fields, ") + Num(total) + L" credits";
	if (!fields.empty()) ore += L", nearest " + Where(fields[0].cell, RefCell());
	Speak(head + L". " + (s.empty() ? L"" : s + L". ") + ore);
}

// Shift+O: what each of your factories is building, and what waits in its queue.
static void SayProduction()
{
	auto me = Me();
	std::vector<std::pair<int, std::wstring>> lines;
	for (int i = 0; i < FactoryClass::Array.Count; i++)
	{
		auto f = FactoryClass::Array[i];
		if (!f || f->Owner != me) continue;
		TechnoTypeClass* cur = f->Object ? f->Object->GetTechnoType() : nullptr;
		TechnoTypeClass* any = cur ? cur : (f->QueuedObjects.Count > 0 ? f->QueuedObjects[0] : nullptr);
		if (!any) continue;
		std::wstring line;
		if (cur)
		{
			line = TypeName(cur);
			if (f->IsDone()) Add(line, cur->WhatAmI() == AbstractType::BuildingType ? L"ready to place" : L"ready");
			else Add(line, Num(f->GetProgress() * 100 / 54) + L" percent");
			if (f->OnHold) Add(line, L"on hold");
		}
		std::vector<std::pair<std::wstring, int>> queue;
		for (int q = 0; q < f->QueuedObjects.Count; q++)
		{
			std::wstring n = TypeName(f->QueuedObjects[q]);
			auto it = std::find_if(queue.begin(), queue.end(), [&](auto& p) { return p.first == n; });
			if (it == queue.end()) queue.push_back({ n, 1 }); else it->second++;
		}
		if (!queue.empty())
		{
			std::wstring qs;
			for (auto& p : queue) Add(qs, p.second > 1 ? Num(p.second) + L" " + p.first : p.first);
			Add(line, L"then " + qs);
		}
		int tab = std::max(0, std::min(3, TabOf(any)));
		lines.push_back({ tab, std::wstring(tabNames[tab]) + L": " + line });
	}
	std::stable_sort(lines.begin(), lines.end(), [](auto& a, auto& b) { return a.first < b.first; });
	std::wstring s;
	for (auto& l : lines) s += (s.empty() ? L"" : L". ") + l.second;
	Speak(s.empty() ? L"Nothing being built" : s);
}

// Says each new unit of yours when it first comes onto the map (out of a factory, a paradrop
// and so on). Units that leave a transport were on the map before, so they are not said again.
static std::vector<TechnoClass*> onMapBefore;
static bool unitsPrimed;
static DWORD unitWatchAt;

static void WatchNewUnits(DWORD now)
{
	if (now - unitWatchAt < 250) return;
	unitWatchAt = now;
	auto me = Me();
	std::vector<TechnoClass*> mine;
	std::vector<std::pair<std::wstring, int>> fresh;
	for (int i = 0; i < TechnoClass::Array.Count; i++)
	{
		auto t = TechnoClass::Array[i];
		if (!t || t->Owner != me || t->WhatAmI() == AbstractType::Building) continue;
		bool known = std::find(onMapBefore.begin(), onMapBefore.end(), t) != onMapBefore.end();
		if (known) { mine.push_back(t); continue; }
		if (!Alive(t)) continue;
		mine.push_back(t);
		if (!unitsPrimed) continue;
		std::wstring n = ObjName(t);
		auto f = std::find_if(fresh.begin(), fresh.end(), [&](auto& p) { return p.first == n; });
		if (f == fresh.end()) fresh.push_back({ n, 1 }); else f->second++;
	}
	onMapBefore.swap(mine);
	unitsPrimed = true;
	if (fresh.empty()) return;
	std::wstring s;
	for (auto& p : fresh) Add(s, p.second > 1 ? Num(p.second) + L" " + p.first : p.first);
	Speak(s + L" ready", false);
}

// Says when a harvester stops for want of ore, or when one comes back to work.
static std::vector<std::pair<TechnoClass*, bool>> harvIdle;
static DWORD harvWatchAt;

static void WatchHarvesters(DWORD now)
{
	if (now - harvWatchAt < 1000) return;
	harvWatchAt = now;
	auto me = Me();
	std::vector<std::pair<TechnoClass*, bool>> cur;
	for (int i = 0; i < TechnoClass::Array.Count; i++)
	{
		auto t = TechnoClass::Array[i];
		if (!Alive(t) || t->Owner != me || !IsHarvester(t)) continue;
		bool idle = !wcscmp(HarvesterState(t), L"idle") && !t->IsSelected;
		auto old = std::find_if(harvIdle.begin(), harvIdle.end(), [&](auto& p) { return p.first == t; });
		if (old != harvIdle.end() && idle && !old->second) Speak(ObjName(t) + L" idle, " + Where(CellOf(t), RefCell()), false);
		cur.push_back({ t, idle });
	}
	harvIdle.swap(cur);
}

// Says when a building finishes, so you know what is waiting to be placed.
static std::vector<int> readyBuildings; // building type indexes already announced
static DWORD buildWatchAt;

static void WatchBuilds(DWORD now)
{
	if (now - buildWatchAt < 500) return;
	buildWatchAt = now;
	std::vector<int> ready;
	auto me = Me();
	for (int i = 0; i < FactoryClass::Array.Count; i++)
	{
		auto f = FactoryClass::Array[i];
		if (!f || f->Owner != me || !f->Object || !f->IsDone()) continue;
		auto t = f->Object->GetTechnoType();
		if (!t || t->WhatAmI() != AbstractType::BuildingType) continue;
		int idx = t->GetArrayIndex();
		ready.push_back(idx);
		if (std::find(readyBuildings.begin(), readyBuildings.end(), idx) == readyBuildings.end())
			Speak(TypeName(t) + L" ready to place", false);
	}
	readyBuildings = ready;
}

// ---------------------------------------------------------------- messages

static std::wstring seenMsg[14];

static void WatchMessages()
{
	auto& ml = MessageListClass::Instance;
	for (int i = 0; i < 14; i++)
	{
		std::wstring text;
		if (!ml.BufferAvail[i]) text = Trim(std::wstring(ml.MessageBuffers[i], wcsnlen(ml.MessageBuffers[i], 162)));
		if (text != seenMsg[i])
		{
			seenMsg[i] = text;
			if (!text.empty()) { Log("MESSAGE " + Utf8(text)); Speak(text, false); }
		}
	}
}

// ---------------------------------------------------------------- keys

struct Key { UINT vk; bool ctrl, shift, alt; };
static std::deque<Key> keyQueue;
static WNDPROC oldProc;
static HWND gameWnd;
static bool swallowed[256];
static bool swallowChar;
static HWND dlgWnd;                 // the game menu (Esc menu and so on) being read, when one is open

static bool Typing()
{
	return MessageListClass::Instance.EditLabel != nullptr;
}

// Which keys the mod takes for itself; the rest go to the game.
static bool Wants(UINT vk, bool ctrl, bool shift, bool alt)
{
	if (alt || Typing() || !Me() || dlgWnd) return false;
	if (mode != Mode::None)
	{
		switch (vk)
		{
		case VK_UP: case VK_DOWN: case VK_HOME: case VK_END: case VK_RETURN: case VK_ESCAPE: case VK_BACK:
		case VK_PRIOR: case VK_NEXT: case VK_SPACE:
			return true;
		}
	}
	switch (vk)
	{
	case VK_PRIOR: case VK_NEXT: return true;
	case VK_HOME: case VK_END: return !ctrl;
	case VK_RETURN: return !shift;
	case 'I': case 'O': return true;
	case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: return ctrl;
	}
	return false;
}

static void HandleKey(const Key& k)
{
	auto me = Me();
	if (!me) return;
	// the game's own sidebar tab keys also open the mod's build menu
	if (!k.ctrl && !k.alt && !k.shift)
	{
		int tab = -1;
		if (k.vk == 'Q') tab = 0; else if (k.vk == 'W') tab = 1; else if (k.vk == 'E') tab = 2; else if (k.vk == 'R') tab = 3;
		if (tab >= 0) { OpenBuild(tab); return; }
	}
	if (mode == Mode::Place)
	{
		switch (k.vk)
		{
		case VK_DOWN: case VK_NEXT: if (!spots.empty()) { spotIndex = (spotIndex + 1) % (int)spots.size(); SaySpot(false); } return;
		case VK_UP: case VK_PRIOR: if (!spots.empty()) { spotIndex = (spotIndex - 1 + (int)spots.size()) % (int)spots.size(); SaySpot(false); } return;
		case VK_HOME: spotIndex = 0; SaySpot(false); return;
		case VK_RETURN: PlaceHere(); return;
		case VK_ESCAPE: placing = nullptr; mode = Mode::Build; Speak(L"Placing cancelled, " + BuildLine(buildItems.empty() ? BuildKey {} : buildItems[menuIndex], true)); return;
		}
		return;
	}
	if (mode == Mode::Build)
	{
		LoadBuildItems();
		int n = (int)buildItems.size();
		if (n == 0 && (k.vk == VK_UP || k.vk == VK_DOWN || k.vk == VK_HOME || k.vk == VK_END || k.vk == VK_RETURN || k.vk == VK_SPACE || k.vk == VK_BACK))
		{
			Speak(std::wstring(tabNames[buildTab]) + L", nothing to build");
			return;
		}
		switch (k.vk)
		{
		case VK_DOWN: if (n) { menuIndex = (menuIndex + 1) % n; SayBuild(false); } return;
		case VK_UP: if (n) { menuIndex = (menuIndex - 1 + n) % n; SayBuild(false); } return;
		case VK_HOME: menuIndex = 0; SayBuild(false); return;
		case VK_END: if (n) { menuIndex = n - 1; SayBuild(false); } return;
		case VK_RETURN: case VK_SPACE: BuildEnter(k.shift ? 5 : 1); return;
		case VK_BACK: BuildBack(); return;
		case VK_ESCAPE: CloseMenu(L"Closed"); return;
		case VK_PRIOR: case VK_NEXT: CloseMenu(nullptr); break; // falls through to the scanner
		default: break; // I, O and the map cursor still work with the menu open
		}
	}
	if (mode == Mode::Action)
	{
		int n = (int)menu.size();
		switch (k.vk)
		{
		case VK_DOWN: if (n) { menuIndex = (menuIndex + 1) % n; SayEntry(false); } return;
		case VK_UP: if (n) { menuIndex = (menuIndex - 1 + n) % n; SayEntry(false); } return;
		case VK_HOME: menuIndex = 0; SayEntry(false); return;
		case VK_END: if (n) { menuIndex = n - 1; SayEntry(false); } return;
		case VK_RETURN: case VK_SPACE:
		{
			if (!n) return;
			auto act = menu[menuIndex].act;
			CloseMenu(nullptr);
			act();
			return;
		}
		case VK_ESCAPE: CloseMenu(L"Closed"); return;
		case VK_PRIOR: case VK_NEXT: CloseMenu(nullptr); break;
		default: break;
		}
	}
	if (k.ctrl && (k.vk == VK_LEFT || k.vk == VK_RIGHT || k.vk == VK_UP || k.vk == VK_DOWN))
	{
		int steps = k.shift ? 1 : 4;
		if (k.vk == VK_LEFT) MoveCursor(-1, 0, steps);
		else if (k.vk == VK_RIGHT) MoveCursor(1, 0, steps);
		else if (k.vk == VK_UP) MoveCursor(0, -1, steps);
		else MoveCursor(0, 1, steps);
		return;
	}
	switch (k.vk)
	{
	case VK_NEXT:
		if (k.ctrl) NextCategory(1); else if (k.shift) NextSub(1); else NextItem(1);
		return;
	case VK_PRIOR:
		if (k.ctrl) NextCategory(-1); else if (k.shift) NextSub(-1); else NextItem(-1);
		return;
	case VK_END:
	{
		Item it;
		if (Pick(it)) { CameraTo(it.cell); Speak(L"Camera on " + it.name); }
		else if (!hasPick) Speak(L"Nothing picked");
		return;
	}
	case VK_HOME:
	{
		Item it;
		if (!Pick(it)) { if (!hasPick) Speak(L"Nothing picked"); return; }
		auto t = generic_cast<TechnoClass*>(it.obj);
		if (!t || t->Owner != me) { Speak(L"Not yours"); return; }
		SelectOnly(t, k.shift);
		return;
	}
	case VK_RETURN:
		OpenActionMenu();
		return;
	case 'I':
		if (k.shift) { Speak(SelectionText()); return; }
		{
			Item it;
			if (Pick(it)) SayInfo(it.obj);
			else if (!hasPick) Speak(SelectionText());
		}
		return;
	case 'O':
		if (k.ctrl) SayHarvesters();
		else if (k.shift) SayProduction();
		else SayMoney();
		return;
	}
}

static LRESULT CALLBACK GameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
	{
		UINT vk = (UINT)wp & 0xFF;
		bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
		bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
		bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
		bool want = Wants(vk, ctrl, shift, alt);
		bool tabKey = !ctrl && !alt && !shift && (vk == 'Q' || vk == 'W' || vk == 'E' || vk == 'R') && !Typing() && Me();
		if (want || (tabKey && !(lp & 0x40000000)))
			keyQueue.push_back({ vk, ctrl, shift, alt });
		if (want)
		{
			swallowed[vk] = true;
			swallowChar = true;
			return 0;
		}
	}
	else if (msg == WM_KEYUP || msg == WM_SYSKEYUP)
	{
		UINT vk = (UINT)wp & 0xFF;
		if (swallowed[vk]) { swallowed[vk] = false; return 0; }
	}
	else if (msg == WM_CHAR && swallowChar)
	{
		swallowChar = false;
		return 0;
	}
	if (msg == WM_KEYDOWN) swallowChar = false;
	return CallWindowProcA(oldProc, hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- the game's own menus (Esc menu, save, load, message boxes)
// These are Westwood owner-drawn Windows dialogs with their own message loop, so the frame tick
// stops while one is open: a message hook on the game's thread reads them and takes the keys.

enum class CK { Other, Button, Check, Radio, Group, Edit, Static, Combo, List, Slider };

static DWORD mainThread;
static HHOOK msgHook;
static DWORD dlgSeenAt;             // when it appeared; it is announced once its open animation is over
static bool dlgAnnounced;
static std::vector<HWND> dlgCtrls;  // the controls you can move to, in the dialog's order
static HWND dlgCur;                 // the current one
static bool dlgSwallowUp[256];
static bool dlgSwallowChar;
static DWORD dlgPollAt, dlgRecheckAt;
static DWORD lastTickAt;
static void DevPad();

static int CopyW(const wchar_t* src, wchar_t* dst, int max)
{
	__try
	{
		int i = 0;
		if (src) for (; i < max - 1 && src[i]; i++) dst[i] = src[i];
		dst[i] = 0;
		return i;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { dst[0] = 0; return 0; }
}

// A WideWstring is one pointer to its characters.
static const wchar_t* WsText(const void* ws)
{
	__try { return ws ? *reinterpret_cast<wchar_t* const*>(ws) : nullptr; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static OwnerDrawDialogElement* El(HWND h)
{
	__try { return OwnerDraw::Dialogs.try_get(h); }
	__except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static DWORD SubProc(HWND h)
{
	__try { auto p = OwnerDraw::SubclassProcs.try_get(h); return p ? (DWORD)(uintptr_t)*p : 0; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static std::wstring CleanText(const std::wstring& s)
{
	std::wstring r;
	for (size_t i = 0; i < s.size(); i++)
	{
		wchar_t c = s[i];
		if (c == L'&') { if (i + 1 < s.size() && s[i + 1] == L'&') { r += c; i++; } continue; }
		if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
		if (c == L' ' && !r.empty() && r.back() == L' ') continue;
		r += c;
	}
	return Trim(r);
}

// Dialog templates hold string table labels such as GUI:Resume; the game draws their text.
static std::wstring Csf(const std::wstring& s)
{
	if (s.size() > 2 && s.size() < 64 && s.find(L':') != std::wstring::npos && s.find(L' ') == std::wstring::npos)
	{
		std::string a = Utf8(s);
		const wchar_t* v = StringTable::LoadString(a.c_str());
		if (v && wcsncmp(v, L"MISSING:", 8)) return v;
	}
	return s;
}

static std::wstring CtrlText(HWND h)
{
	wchar_t buf[1024];
	std::wstring s;
	auto e = El(h);
	if (e && CopyW(e->TextBuffer, buf, 1024)) s = CleanText(buf);
	if (s.empty())
	{
		buf[0] = 0;
		GetWindowTextW(h, buf, 1024);
		s = CleanText(Csf(buf));
	}
	if (s.rfind(L"MISSING:", 0) == 0) s.clear();
	return s;
}

static CK KindOf(HWND h)
{
	char cls[64] = {};
	GetClassNameA(h, cls, sizeof cls);
	LONG st = GetWindowLongA(h, GWL_STYLE);
	auto e = El(h);
	int t = e ? (int)e->ControlType : -1;
	switch (SubProc(h))
	{
	case 0x6163A0: return CK::Check;
	case 0x616980: return CK::Radio;
	case 0x61E700: return CK::Group;
	}
	if (t == 0 || !_stricmp(cls, "Button"))
	{
		switch (st & BS_TYPEMASK)
		{
		case BS_CHECKBOX: case BS_AUTOCHECKBOX: case BS_3STATE: case BS_AUTO3STATE: return CK::Check;
		case BS_RADIOBUTTON: case BS_AUTORADIOBUTTON: return CK::Radio;
		case BS_GROUPBOX: return CK::Group;
		}
		return CK::Button;
	}
	if (t == 1 || !_stricmp(cls, "Edit")) return CK::Edit;
	if (t == 2 || !_stricmp(cls, "Static")) return CK::Static;
	if (t == 3 || !_stricmp(cls, "ComboBox")) return CK::Combo;
	if (t == 4 || !_stricmp(cls, "ListBox")) return CK::List;
	if (t == 7 || !_stricmp(cls, "msctls_trackbar32")) return CK::Slider;
	return CK::Other;
}

static bool Focusable(CK k)
{
	return k == CK::Button || k == CK::Check || k == CK::Radio || k == CK::Edit || k == CK::Combo || k == CK::List || k == CK::Slider;
}

static bool IsChecked(HWND h)
{
	if (auto e = El(h)) return e->AsCheckbox().CheckState() != 0;
	return SendMessageA(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static int ListCellsText(WWUIListBoxColumnArray* cols, int row, wchar_t* out, int max)
{
	__try
	{
		int n = 0;
		out[0] = 0;
		if (!cols) return 0;
		for (int c = 0; c < cols->Count; c++)
		{
			auto& col = cols->Items[c];
			if (row < 0 || row >= col.CellCount) continue;
			for (int part = 0; part < 2; part++)
			{
				auto& cell = col.Cells[row];
				const wchar_t* t = *reinterpret_cast<wchar_t* const*>(part ? &cell.SecondaryText : &cell.PrimaryText);
				if (!t || !t[0]) continue;
				if (n && n < max - 3) { out[n++] = L','; out[n++] = L' '; }
				for (int i = 0; t[i] && n < max - 1; i++) out[n++] = t[i];
				out[n] = 0;
			}
		}
		return n;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return 0; }
}

// Westwood lists keep their texts in a chain of entries.
static int EntryText(void* first, int index, wchar_t* out, int max)
{
	__try
	{
		auto e = static_cast<WWUIListBoxTextEntry*>(first);
		for (int i = 0; e && i < index; i++) e = e->Next;
		out[0] = 0;
		if (!e || !e->Text) return 0;
		if (e->IsWide) return CopyW(e->Text, out, max);
		const char* a = reinterpret_cast<const char*>(e->Text);
		int n = 0;
		for (; a[n] && n < max - 1; n++) out[n] = (unsigned char)a[n];
		out[n] = 0;
		return n;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return 0; }
}

static std::wstring ListItem(HWND h, int i)
{
	wchar_t buf[512];
	auto e = El(h);
	std::wstring s;
	if (GetWindowLongA(h, GWL_STYLE) & LBS_HASSTRINGS)
	{
		LRESULT len = SendMessageW(h, LB_GETTEXTLEN, i, 0);
		if (len > 0 && len < 511) { SendMessageW(h, LB_GETTEXT, i, (LPARAM)buf); buf[len] = 0; s = CleanText(buf); }
	}
	if (s.empty() && e && EntryText(e->AsListBox().TextEntries(), i, buf, 512)) s = CleanText(buf);
	if (e && ListCellsText(e->AsListBox().Columns(), i, buf, 512))
	{
		std::wstring cells = CleanText(buf);
		if (s.find(cells) == std::wstring::npos) Add(s, cells);
	}
	return s.empty() ? L"item " + Num(i + 1) : s;
}

static std::wstring ComboItem(HWND h, int i)
{
	wchar_t buf[512];
	auto e = El(h);
	if (e && EntryText(e->AsComboBox().TextEntries(), i, buf, 512)) return CleanText(buf);
	LRESULT len = SendMessageW(h, CB_GETLBTEXTLEN, i, 0);
	if (len > 0 && len < 511) { SendMessageW(h, CB_GETLBTEXT, i, (LPARAM)buf); buf[len] = 0; return CleanText(buf); }
	return L"item " + Num(i + 1);
}

// Westwood sliders keep their range in the control data; the trackbar range messages answer 0.
static int SliderPos(HWND h) { return (int)SendMessageA(h, 0x400, 0, 0); }
static int SliderMin(HWND h)
{
	if (auto e = El(h)) return e->AsSlider().RangeMin();
	return (int)SendMessageA(h, 0x401, 0, 0);
}
static int SliderMax(HWND h)
{
	if (auto e = El(h))
	{
		auto s = e->AsSlider();
		if (s.RangeSpan() > 0) return s.RangeMin() + s.RangeSpan();
	}
	return (int)SendMessageA(h, 0x402, 0, 0);
}

static RECT RectOf(HWND h) { RECT r {}; GetWindowRect(h, &r); return r; }

struct StaticText { HWND h; std::wstring text; };

static std::vector<StaticText> DialogStatics(HWND dlg)
{
	std::vector<StaticText> out;
	EnumChildWindows(dlg, [](HWND h, LPARAM p) -> BOOL
	{
		if (!IsWindowVisible(h) || KindOf(h) != CK::Static) return TRUE;
		int id = GetDlgCtrlID(h);
		if (id == OwnerDraw::TooltipText || id == OwnerDraw::TransitionMovie) return TRUE;
		std::wstring t = CtrlText(h);
		if (!t.empty()) reinterpret_cast<std::vector<StaticText>*>(p)->push_back({ h, t });
		return TRUE;
	}, (LPARAM)&out);
	return out;
}

// The text beside a control: to its left on the same row, else just above it.
static HWND LabelOf(HWND c, const std::vector<StaticText>& statics)
{
	RECT r = RectOf(c);
	HWND best = nullptr; int bestGap = INT_MAX;
	for (auto& s : statics)
	{
		RECT l = RectOf(s.h);
		bool vOverlap = l.top < r.bottom && l.bottom > r.top;
		if (vOverlap && l.right <= r.left + 6 && r.left - l.right <= 220 && r.left - l.right < bestGap) { bestGap = r.left - l.right; best = s.h; }
	}
	if (best) return best;
	for (auto& s : statics)
	{
		RECT l = RectOf(s.h);
		bool hOverlap = l.left < r.right && l.right > r.left;
		if (hOverlap && l.bottom <= r.top + 4 && r.top - l.bottom <= 30 && r.top - l.bottom < bestGap) { bestGap = r.top - l.bottom; best = s.h; }
	}
	return best;
}

// The text to the right of a slider that shows its setting ("Slow", "High").
static HWND ValueLabelOf(HWND c, const std::vector<StaticText>& statics)
{
	RECT r = RectOf(c);
	HWND best = nullptr; int bestGap = INT_MAX;
	for (auto& s : statics)
	{
		RECT l = RectOf(s.h);
		bool vOverlap = l.top < r.bottom && l.bottom > r.top;
		int gap = l.left - r.right;
		if (vOverlap && gap >= -6 && gap <= 160 && gap < bestGap) { bestGap = gap; best = s.h; }
	}
	return best;
}

static std::wstring CtrlName(HWND h, CK k, const std::vector<StaticText>& statics)
{
	std::wstring name;
	if (k == CK::Button || k == CK::Check || k == CK::Radio) name = CtrlText(h);
	if (name.empty())
	{
		HWND l = LabelOf(h, statics);
		for (auto& s : statics) if (s.h == l) name = s.text;
		while (!name.empty() && name.back() == L':') name.pop_back();
	}
	return name;
}

static std::wstring CtrlValue(HWND h, CK k)
{
	switch (k)
	{
	case CK::Check: return IsChecked(h) ? L"checked" : L"not checked";
	case CK::Radio: return IsChecked(h) ? L"selected" : L"not selected";
	case CK::Slider:
	{
		int lo = SliderMin(h), hi = SliderMax(h), p = SliderPos(h);
		std::wstring pos = hi - lo <= 10 ? Num(p - lo + 1) + L" of " + Num(hi - lo + 1)
			: Num(hi > lo ? (p - lo) * 100 / (hi - lo) : 0) + L" percent";
		auto statics = DialogStatics(GetParent(h));
		std::wstring word;
		if (HWND v = ValueLabelOf(h, statics)) for (auto& s : statics) if (s.h == v) word = s.text;
		return word.empty() ? pos : word + L", " + pos;
	}
	case CK::List:
	{
		int n = (int)SendMessageA(h, LB_GETCOUNT, 0, 0), s = (int)SendMessageA(h, LB_GETCURSEL, 0, 0);
		if (n <= 0) return L"empty";
		if (s < 0 || s >= n) return Num(n) + L" items";
		return ListItem(h, s) + L", " + Num(s + 1) + L" of " + Num(n);
	}
	case CK::Combo:
	{
		int s = (int)SendMessageA(h, CB_GETCURSEL, 0, 0);
		return s < 0 ? L"none" : ComboItem(h, s);
	}
	case CK::Edit:
	{
		std::wstring t;
		if (auto e = El(h))
		{
			wchar_t buf[512];
			if (CopyW(WsText(e->AsNewEdit().Text()), buf, 512)) t = buf;
		}
		if (t.empty()) { wchar_t buf[512] = {}; GetWindowTextW(h, buf, 512); t = buf; }
		return t.empty() ? L"blank" : t;
	}
	}
	return L"";
}

static const wchar_t* RoleOf(CK k)
{
	switch (k)
	{
	case CK::Button: return L"button";
	case CK::Check: return L"check box";
	case CK::Radio: return L"radio button";
	case CK::Edit: return L"edit";
	case CK::Combo: return L"combo box";
	case CK::List: return L"list";
	case CK::Slider: return L"slider";
	}
	return L"";
}

static int DlgIndexOf(HWND h)
{
	for (size_t i = 0; i < dlgCtrls.size(); i++) if (dlgCtrls[i] == h) return (int)i;
	return -1;
}

static std::wstring CtrlLine(HWND h)
{
	auto statics = DialogStatics(dlgWnd);
	CK k = KindOf(h);
	std::wstring s = CtrlName(h, k, statics);
	Add(s, RoleOf(k));
	std::wstring v = CtrlValue(h, k);
	if (!v.empty() && v != s) Add(s, v);
	if (!IsWindowEnabled(h)) Add(s, L"unavailable");
	int i = DlgIndexOf(h);
	if (i >= 0) Add(s, Num(i + 1) + L" of " + Num((int)dlgCtrls.size()));
	return s;
}

static void LoadCtrls()
{
	dlgCtrls.clear();
	EnumChildWindows(dlgWnd, [](HWND h, LPARAM) -> BOOL
	{
		if (!IsWindowVisible(h)) return TRUE;
		// skip the parts of a combo box or list (their drop list, scroll bar)
		HWND p = GetParent(h);
		if (p && p != dlgWnd)
		{
			CK pk = KindOf(p);
			if (pk == CK::Combo || pk == CK::List) return TRUE;
		}
		if (Focusable(KindOf(h))) dlgCtrls.push_back(h);
		return TRUE;
	}, 0);
	// the order you see them in: top to bottom, then left to right
	std::stable_sort(dlgCtrls.begin(), dlgCtrls.end(), [](HWND a, HWND b)
	{
		RECT ra = RectOf(a), rb = RectOf(b);
		int rowA = (ra.top + 6) / 12, rowB = (rb.top + 6) / 12;
		return rowA != rowB ? rowA < rowB : ra.left < rb.left;
	});
	if (DlgIndexOf(dlgCur) < 0) dlgCur = nullptr;
}

static BOOL CALLBACK CollectDialogs(HWND h, LPARAM p)
{
	char cls[16] = {};
	GetClassNameA(h, cls, sizeof cls);
	if (!strcmp(cls, "#32770") && IsWindowVisible(h)) reinterpret_cast<std::vector<HWND>*>(p)->push_back(h);
	return TRUE;
}

static std::vector<HWND> AllDialogs()
{
	std::vector<HWND> v;
	EnumThreadWindows(mainThread, CollectDialogs, (LPARAM)&v);
	if (gameWnd)
	{
		std::vector<HWND> kids;
		EnumChildWindows(gameWnd, CollectDialogs, (LPARAM)&kids);
		for (HWND h : kids) if (GetParent(h) == gameWnd) v.push_back(h);
	}
	return v;
}

// The dialog you are in: enabled, and no other open dialog sits on top of it.
static HWND FindDialog()
{
	auto v = AllDialogs();
	for (HWND h : v)
	{
		if (!IsWindowEnabled(h)) continue;
		bool covered = false;
		for (HWND o : v)
			if (o != h && IsWindowEnabled(o) && (IsChild(h, o) || GetWindow(o, GW_OWNER) == h)) covered = true;
		if (!covered) return h;
	}
	return nullptr;
}

static std::wstring DialogIntro()
{
	auto statics = DialogStatics(dlgWnd);
	std::vector<HWND> used;
	for (HWND c : dlgCtrls)
	{
		if (HWND l = LabelOf(c, statics)) used.push_back(l);
		if (KindOf(c) == CK::Slider) if (HWND v = ValueLabelOf(c, statics)) used.push_back(v);
	}
	std::wstring s = CtrlText(dlgWnd);
	for (auto& st : statics)
		if (std::find(used.begin(), used.end(), st.h) == used.end()) Add(s, st.text);
	return s;
}

static void DlgFocus(HWND h, bool withIntro)
{
	dlgCur = h;
	std::wstring s = withIntro ? DialogIntro() : L"";
	if (h)
	{
		if (KindOf(h) == CK::Edit) SetFocus(h);
		Add(s, CtrlLine(h));
	}
	else if (withIntro && s.empty()) s = L"Menu";
	Speak(s);
}

static void DlgPoll(DWORD now)
{
	HWND d = FindDialog();
	if (d != dlgWnd)
	{
		dlgWnd = d; dlgCur = nullptr; dlgAnnounced = false; dlgSeenAt = now;
		dlgCtrls.clear();
		if (d)
		{
			char cls[16] = {}; GetClassNameA(d, cls, sizeof cls);
			Log("DIALOG open " + Utf8(CtrlText(d)) + " id=" + std::to_string(El(d) ? El(d)->DialogID : -1));
		}
		else Log("DIALOG closed");
	}
	if (!dlgWnd) return;
	LoadCtrls();
	if (!dlgAnnounced && now - dlgSeenAt >= 300)
	{
		dlgAnnounced = true;
		HWND f = GetFocus();
		HWND first = nullptr;
		for (HWND c : dlgCtrls) if (c == f || IsChild(c, f)) first = c;
		if (!first) for (HWND c : dlgCtrls) if (IsWindowEnabled(c)) { first = c; break; }
		DlgFocus(first, true);
	}
	if (dlgRecheckAt && now >= dlgRecheckAt)
	{
		dlgRecheckAt = 0;
		if (dlgCur && IsWindow(dlgCur)) Speak(CtrlValue(dlgCur, KindOf(dlgCur)));
	}
}

static void DlgMove(int dir)
{
	int n = (int)dlgCtrls.size();
	if (!n) { Speak(L"No controls"); return; }
	int i = DlgIndexOf(dlgCur);
	i = i < 0 ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
	DlgFocus(dlgCtrls[i], false);
}

static void SetSlider(HWND h, int pos)
{
	int lo = SliderMin(h), hi = SliderMax(h);
	pos = std::max(lo, std::min(hi, pos));
	SendMessageA(h, 0x405, TRUE, pos);
	HWND p = GetParent(h);
	const WORD thumbPosition = 4, endTrack = 8; // TB_THUMBPOSITION, TB_ENDTRACK
	PostMessageA(p, WM_HSCROLL, MAKEWPARAM(thumbPosition, pos), (LPARAM)h);
	PostMessageA(p, WM_HSCROLL, MAKEWPARAM(endTrack, 0), (LPARAM)h);
	Log("DLG slider " + std::to_string(pos));
}

static void Notify(HWND h, WORD code)
{
	PostMessageA(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), code), (LPARAM)h);
}

static void DlgPress(HWND h)
{
	if (!IsWindowEnabled(h)) { Speak(L"unavailable"); return; }
	CK k = KindOf(h);
	Log("DLG press " + Utf8(CtrlText(h)) + " id=" + std::to_string(GetDlgCtrlID(h)));
	switch (k)
	{
	case CK::Button: Notify(h, BN_CLICKED); break;
	case CK::Check: case CK::Radio: PostMessageA(h, BM_CLICK, 0, 0); dlgRecheckAt = GetTickCount() + 200; break;
	case CK::List: Notify(h, LBN_DBLCLK); break;
	default: break;
	}
}

// Escape: the menu's own way back, when it has one.
static bool DlgCancel()
{
	static const wchar_t* words[] = { L"Resume", L"Cancel", L"Back", L"Close", L"Done", L"No", L"Return" };
	for (HWND h : dlgCtrls)
		if (KindOf(h) == CK::Button && IsWindowEnabled(h) && GetDlgCtrlID(h) == IDCANCEL) { DlgPress(h); return true; }
	for (HWND h : dlgCtrls)
	{
		if (KindOf(h) != CK::Button || !IsWindowEnabled(h)) continue;
		std::wstring t = CtrlText(h);
		for (auto w : words) if (_wcsnicmp(t.c_str(), w, wcslen(w)) == 0) { DlgPress(h); return true; }
	}
	return false;
}

static void DlgSayAll()
{
	std::wstring s = DialogIntro();
	for (HWND h : dlgCtrls) Add(s, CtrlLine(h));
	Speak(s);
}

// A key while a menu is open; true when the mod used it.
static bool DlgKey(const Key& k)
{
	if (k.alt) return false;
	HWND h = dlgCur;
	CK kind = h ? KindOf(h) : CK::Other;
	switch (k.vk)
	{
	case VK_TAB: DlgMove(k.shift ? -1 : 1); return true;
	case VK_F5: DlgSayAll(); return true;
	case VK_F6: { std::wstring s = DialogIntro(); if (h) Add(s, CtrlLine(h)); Speak(s); return true; }
	case VK_ESCAPE: return DlgCancel();
	}
	if (kind == CK::Edit)
	{
		switch (k.vk)
		{
		case VK_UP: case VK_DOWN: DlgMove(k.vk == VK_UP ? -1 : 1); return true;
		case VK_INSERT: Speak(CtrlValue(h, kind)); return true;
		}
		return false; // typing, Enter, Backspace and the cursor keys go to the edit
	}
	if (kind == CK::List)
	{
		int n = (int)SendMessageA(h, LB_GETCOUNT, 0, 0), s = (int)SendMessageA(h, LB_GETCURSEL, 0, 0), to = s;
		switch (k.vk)
		{
		case VK_UP: to = s - 1; break;
		case VK_DOWN: to = s + 1; break;
		case VK_PRIOR: to = s - 10; break;
		case VK_NEXT: to = s + 10; break;
		case VK_HOME: to = 0; break;
		case VK_END: to = n - 1; break;
		default: to = -2;
		}
		if (to != -2)
		{
			if (n <= 0) { Speak(L"empty"); return true; }
			to = std::max(0, std::min(n - 1, to));
			if (to != s) { SendMessageA(h, LB_SETCURSEL, to, 0); Notify(h, LBN_SELCHANGE); }
			Speak(ListItem(h, to) + L", " + Num(to + 1) + L" of " + Num(n));
			return true;
		}
	}
	if (kind == CK::Combo && (k.vk == VK_UP || k.vk == VK_DOWN || k.vk == VK_LEFT || k.vk == VK_RIGHT))
	{
		int n = (int)SendMessageA(h, CB_GETCOUNT, 0, 0), s = (int)SendMessageA(h, CB_GETCURSEL, 0, 0);
		int to = std::max(0, std::min(n - 1, s + ((k.vk == VK_UP || k.vk == VK_LEFT) ? -1 : 1)));
		if (n > 0 && to != s) { SendMessageA(h, CB_SETCURSEL, to, 0); Notify(h, CBN_SELCHANGE); }
		Speak(n > 0 ? ComboItem(h, to) : L"empty");
		return true;
	}
	if (kind == CK::Slider && (k.vk == VK_LEFT || k.vk == VK_RIGHT || k.vk == VK_PRIOR || k.vk == VK_NEXT || k.vk == VK_HOME || k.vk == VK_END))
	{
		int lo = SliderMin(h), hi = SliderMax(h), p = SliderPos(h);
		int step = hi - lo <= 20 ? 1 : (hi - lo) / 20;
		if (k.vk == VK_PRIOR || k.vk == VK_NEXT) step = std::max(step, (hi - lo) / 5);
		int to = p;
		switch (k.vk)
		{
		case VK_LEFT: case VK_PRIOR: to = p - step; break;
		case VK_RIGHT: case VK_NEXT: to = p + step; break;
		case VK_HOME: to = lo; break;
		case VK_END: to = hi; break;
		}
		SetSlider(h, to);
		dlgRecheckAt = GetTickCount() + 150; // the setting's text changes once the menu has seen the move
		return true;
	}
	switch (k.vk)
	{
	case VK_UP: DlgMove(-1); return true;
	case VK_DOWN: DlgMove(1); return true;
	case VK_HOME: if (!dlgCtrls.empty()) DlgFocus(dlgCtrls.front(), false); return true;
	case VK_END: if (!dlgCtrls.empty()) DlgFocus(dlgCtrls.back(), false); return true;
	case VK_LEFT: case VK_RIGHT: return true;
	case VK_RETURN: case VK_SPACE: if (h) DlgPress(h); return true;
	}
	if (k.vk >= 'A' && k.vk <= 'Z' && !k.ctrl)
	{
		int n = (int)dlgCtrls.size(), start = DlgIndexOf(h);
		auto statics = DialogStatics(dlgWnd);
		for (int j = 1; j <= n; j++)
		{
			HWND c = dlgCtrls[(start + j + n) % n];
			std::wstring name = CtrlName(c, KindOf(c), statics);
			if (!name.empty() && towupper(name[0]) == (wchar_t)k.vk) { DlgFocus(c, false); return true; }
		}
		return true;
	}
	return false;
}

static void ColumnsInfo(WWUIListBoxColumnArray* cols, char* out, int max)
{
	__try
	{
		int n = 0;
		out[0] = 0;
		if (!cols) return;
		n += _snprintf(out + n, max - n, " cols=%d", cols->Count);
		for (int c = 0; c < cols->Count && n < max - 80; c++)
		{
			auto& col = cols->Items[c];
			n += _snprintf(out + n, max - n, " [x=%d w=%d cells=%d", col.X, col.Width, col.CellCount);
			for (int r = 0; r < col.CellCount && r < 2 && n < max - 60; r++)
				n += _snprintf(out + n, max - n, " fmt=%d img=%p val=%d", (int)col.Cells[r].Format, (void*)col.Cells[r].Image, col.Cells[r].Value);
			n += _snprintf(out + n, max - n, "]");
		}
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { }
	out[max - 1] = 0;
}

static void DlgDump()
{
	Log("dialogs: focus=" + std::to_string((DWORD)(uintptr_t)GetFocus()) + " current=" + std::to_string((DWORD)(uintptr_t)OwnerDraw::CurrentDialogHwnd)
		+ " game=" + std::to_string((DWORD)(uintptr_t)gameWnd));
	struct Ctx { int depth; };
	auto one = [](HWND h, int depth)
	{
		char cls[64] = {}; GetClassNameA(h, cls, sizeof cls);
		wchar_t raw[256] = {}; GetWindowTextW(h, raw, 256);
		RECT r = RectOf(h);
		auto e = El(h);
		CK k = KindOf(h);
		std::string line(depth * 2, ' ');
		line += std::to_string((DWORD)(uintptr_t)h) + " " + cls + " id=" + std::to_string(GetDlgCtrlID(h))
			+ " style=" + std::to_string((DWORD)GetWindowLongA(h, GWL_STYLE)) + (IsWindowVisible(h) ? " vis" : " hid") + (IsWindowEnabled(h) ? "" : " disabled")
			+ " rect=" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom)
			+ " el=" + (e ? std::to_string((int)e->ControlType) + "/" + std::to_string(e->DialogID) : std::string("-"))
			+ " sub=" + std::to_string(SubProc(h)) + " kind=" + std::to_string((int)k)
			+ " raw=\"" + Utf8(raw) + "\" text=\"" + Utf8(CtrlText(h)) + "\"";
		if (Focusable(k)) line += " value=\"" + Utf8(CtrlValue(h, k)) + "\"";
		if (k == CK::List || k == CK::Combo)
		{
			int n = (int)SendMessageA(h, k == CK::List ? LB_GETCOUNT : CB_GETCOUNT, 0, 0);
			line += " count=" + std::to_string(n);
			for (int i = 0; i < n && i < 12; i++) line += " [" + Utf8(k == CK::List ? ListItem(h, i) : ComboItem(h, i)) + "]";
		}
		if (k == CK::Check || k == CK::Radio) line += " bm=" + std::to_string((int)SendMessageA(h, BM_GETCHECK, 0, 0));
		if (k == CK::Slider && e)
		{
			auto s = e->AsSlider();
			line += " msg=" + std::to_string((int)SendMessageA(h, 0x400, 0, 0)) + "/" + std::to_string((int)SendMessageA(h, 0x401, 0, 0)) + "/" + std::to_string((int)SendMessageA(h, 0x402, 0, 0))
				+ " span=" + std::to_string(s.RangeSpan()) + " off=" + std::to_string(s.PositionOffset()) + " min=" + std::to_string(s.RangeMin())
				+ " step=" + std::to_string(s.StepValue()) + " thumb=" + std::to_string(s.ThumbOffsetPixels());
		}
		if (k == CK::List && e)
		{
			wchar_t buf[256];
			for (int i = 0; i < 3; i++)
			{
				EntryText(e->AsListBox().TextEntries(), i, buf, 256);
				line += " entry" + std::to_string(i) + "=\"" + Utf8(buf) + "\"";
			}
			char info[600];
			ColumnsInfo(e->AsListBox().Columns(), info, sizeof info);
			line += info;
		}
		Log(line);
	};
	for (HWND d : AllDialogs())
	{
		one(d, 0);
		std::vector<HWND> kids;
		EnumChildWindows(d, [](HWND h, LPARAM p) -> BOOL { reinterpret_cast<std::vector<HWND>*>(p)->push_back(h); return TRUE; }, (LPARAM)&kids);
		for (HWND c : kids)
		{
			int depth = 1;
			for (HWND p = GetParent(c); p && p != d; p = GetParent(p)) depth++;
			one(c, depth);
		}
	}
	std::vector<HWND> top;
	EnumThreadWindows(mainThread, [](HWND h, LPARAM p) -> BOOL { reinterpret_cast<std::vector<HWND>*>(p)->push_back(h); return TRUE; }, (LPARAM)&top);
	for (HWND h : top) { char cls[64] = {}; GetClassNameA(h, cls, sizeof cls); Log("top " + std::to_string((DWORD)(uintptr_t)h) + " " + cls + (IsWindowVisible(h) ? " vis" : " hid")); }
}

static void HookBody(MSG* m)
{
	DWORD now = GetTickCount();
	if (now - dlgPollAt >= 100)
	{
		dlgPollAt = now;
		DlgPoll(now);
		if (now - lastTickAt > 300) DevPad(); // the frame tick is stopped while a menu is open
	}
	UINT msg = m->message;
	if (msg == WM_KEYUP || msg == WM_SYSKEYUP)
	{
		UINT vk = (UINT)m->wParam & 0xFF;
		if (dlgSwallowUp[vk]) { dlgSwallowUp[vk] = false; m->message = WM_NULL; }
		return;
	}
	if (!dlgWnd) return;
	if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
	{
		UINT vk = (UINT)m->wParam & 0xFF;
		Key k { vk, (GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0, (GetKeyState(VK_MENU) & 0x8000) != 0 };
		if (!dlgAnnounced) { dlgAnnounced = true; LoadCtrls(); }
		if (DlgKey(k)) { dlgSwallowUp[vk] = true; dlgSwallowChar = true; m->message = WM_NULL; }
		else dlgSwallowChar = false;
	}
	else if (msg == WM_CHAR)
	{
		if (dlgSwallowChar) { dlgSwallowChar = false; m->message = WM_NULL; }
		else if (dlgCur && KindOf(dlgCur) == CK::Edit && m->wParam >= 32) Speak(std::wstring(1, (wchar_t)m->wParam));
	}
}

static void HookFailed()
{
	static int failures;
	if (failures++ < 20) Log("ERROR: exception in the menu hook");
}

static void SafeHookBody(MSG* m)
{
	__try { HookBody(m); }
	__except (EXCEPTION_EXECUTE_HANDLER) { HookFailed(); }
}

static LRESULT CALLBACK MsgHook(int code, WPARAM wp, LPARAM lp)
{
	if (code >= 0 && wp == PM_REMOVE && lp) SafeHookBody(reinterpret_cast<MSG*>(lp));
	return CallNextHookEx(msgHook, code, wp, lp);
}

// ---------------------------------------------------------------- dev pad (for testing without real keys)

static UINT KeyByName(const std::string& n)
{
	static const struct { const char* name; UINT vk; } names[] = {
		{ "PageDown", VK_NEXT }, { "PageUp", VK_PRIOR }, { "Home", VK_HOME }, { "End", VK_END }, { "Enter", VK_RETURN },
		{ "Escape", VK_ESCAPE }, { "Up", VK_UP }, { "Down", VK_DOWN }, { "Left", VK_LEFT }, { "Right", VK_RIGHT },
		{ "Back", VK_BACK }, { "Backspace", VK_BACK }, { "Space", VK_SPACE }, { "Tab", VK_TAB },
	};
	for (auto& k : names) if (_stricmp(k.name, n.c_str()) == 0) return k.vk;
	if (n.size() == 1) return (UINT)toupper((unsigned char)n[0]);
	if ((n[0] == 'F' || n[0] == 'f') && n.size() <= 3) return VK_F1 + atoi(n.c_str() + 1) - 1;
	return 0;
}

static void DevPad()
{
	std::wstring path = modDir + L"RA2AccessGame_cmd.txt";
	HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (f == INVALID_HANDLE_VALUE) return;
	char buf[2048]; DWORD n = 0;
	ReadFile(f, buf, sizeof buf - 1, &n, nullptr);
	CloseHandle(f);
	DeleteFileW(path.c_str());
	buf[n] = 0;
	std::string all(buf);
	size_t pos = 0;
	while (pos < all.size())
	{
		size_t end = all.find('\n', pos); if (end == std::string::npos) end = all.size();
		std::string line = all.substr(pos, end - pos); pos = end + 1;
		while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
		if (line.empty()) continue;
		Log("CMD " + line);
		if (line.rfind("key ", 0) == 0)
		{
			std::string k = line.substr(4);
			Key key { 0, false, false, false };
			for (;;)
			{
				if (k.rfind("Ctrl+", 0) == 0) { key.ctrl = true; k = k.substr(5); }
				else if (k.rfind("Shift+", 0) == 0) { key.shift = true; k = k.substr(6); }
				else break;
			}
			key.vk = KeyByName(k);
			if (!key.vk) { Log("unknown key " + k); continue; }
			if (dlgWnd)
			{
				if (!dlgAnnounced) { dlgAnnounced = true; LoadCtrls(); }
				if (!DlgKey(key))
				{
					HWND to = GetFocus() ? GetFocus() : dlgWnd;
					PostMessageA(to, WM_KEYDOWN, key.vk, 1);
					PostMessageA(to, WM_KEYUP, key.vk, 0xC0000001);
				}
				continue;
			}
			bool tabKey = !key.ctrl && !key.shift && (key.vk == 'Q' || key.vk == 'W' || key.vk == 'E' || key.vk == 'R');
			if (Wants(key.vk, key.ctrl, key.shift, false) || (tabKey && !gameWnd)) keyQueue.push_back(key); // the window gets tab keys and queues them
			if (!Wants(key.vk, key.ctrl, key.shift, false) && gameWnd)
			{
				PostMessageA(gameWnd, WM_KEYDOWN, key.vk, 1);
				PostMessageA(gameWnd, WM_KEYUP, key.vk, 0xC0000001);
			}
		}
		else if (line == "sel") Log("SELECTION " + Utf8(SelectionText()));
		else if (line == "money") SayMoney();
		else if (line == "dlg") DlgDump();
		else if (line == "quit") { Log("quitting"); TerminateProcess(GetCurrentProcess(), 0); } // closing the window leaves the game hanging
		else if (line == "dump")
		{
			for (int c = 0; c < CatCount; c++)
			{
				std::vector<Item> v; Collect(c, v);
				Log(Utf8(catNames[c]) + ": " + std::to_string(v.size()));
				for (size_t i = 0; i < v.size() && i < 30; i++)
					Log("  " + Utf8(v[i].name) + " at " + std::to_string(v[i].cell.X) + "," + std::to_string(v[i].cell.Y) + " " + Utf8(Where(v[i].cell, RefCell())));
			}
			for (int t = 0; t < 4; t++)
			{
				std::vector<BuildKey> list;
				ListBuildable(t, list);
				Log("tab " + std::to_string(t) + ": " + std::to_string(list.size()) + " (sidebar count " + std::to_string(SidebarClass::Instance.Tabs[t].CameoCount) + ")");
				for (auto& k : list) Log("  " + Utf8(BuildLine(k, false)));
			}
			auto& ml = MessageListClass::Instance;
			for (int i = 0; i < 14; i++) Log("msg " + std::to_string(i) + " avail=" + std::to_string((int)ml.BufferAvail[i]) + " " + Utf8(std::wstring(ml.MessageBuffers[i], wcsnlen(ml.MessageBuffers[i], 162))));
		}
	}
}

// ---------------------------------------------------------------- the frame tick

static bool started;
static bool inGame;
static DWORD lastPad;

// Testing aid that works even when the game is stuck: "kill" in the command file ends the game.
static DWORD WINAPI KillWatch(void*)
{
	std::wstring path = modDir + L"RA2AccessGame_cmd.txt";
	for (;;)
	{
		Sleep(500);
		HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
		if (f == INVALID_HANDLE_VALUE) continue;
		char buf[8] = {}; DWORD n = 0;
		ReadFile(f, buf, 4, &n, nullptr);
		CloseHandle(f);
		if (n == 4 && !memcmp(buf, "kill", 4))
		{
			DeleteFileW(path.c_str());
			Log("killed from the command file");
			TerminateProcess(GetCurrentProcess(), 0);
		}
	}
}

static void Start()
{
	CreateThread(nullptr, 0, KillWatch, nullptr, 0, nullptr);
	started = true;
	speechWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	CreateThread(nullptr, 0, SpeechWorker, nullptr, 0, nullptr);
	mainThread = GetCurrentThreadId();
	msgHook = SetWindowsHookExW(WH_GETMESSAGE, MsgHook, nullptr, mainThread);
	Log(std::string("Red Alert 2 Access game mod 0.4 started") + (msgHook ? "" : ", menu hook failed"));
}

static void TickBody()
{
	if (!started) Start();
	DWORD now = GetTickCount();
	lastTickAt = now;
	HWND w = Game::hWnd;
	if (w && w != gameWnd)
	{
		gameWnd = w;
		oldProc = (WNDPROC)SetWindowLongA(w, GWL_WNDPROC, (LONG)(LONG_PTR)GameProc);
		Log("window hooked");
	}
	auto me = Me();
	if (!me)
	{
		inGame = false;
		return;
	}
	if (!inGame)
	{
		inGame = true;
		baseKnown = false; hasPick = false; mode = Mode::None; lastSel.clear(); readyBuildings.clear();
		curCat = CatUnits; curSub = 0; onMapBefore.clear(); unitsPrimed = false; harvIdle.clear(); harvestSamples.clear(); harvestSampleAt = 0;
		for (auto& s : seenMsg) s.clear();
		Log("match started, player " + Utf8(Trim(me->UIName)));
		Speak(L"Red Alert 2 Access ready", false);
	}
	if (now - lastPad > 200) { lastPad = now; DevPad(); }
	while (!keyQueue.empty())
	{
		Key k = keyQueue.front(); keyQueue.pop_front();
		HandleKey(k);
	}
	if (recheckAt && now >= recheckAt)
	{
		recheckAt = 0;
		if (mode == Mode::Build)
		{
			LoadBuildItems();
			Speak(BuildLine(recheckItem, false), false);
		}
	}
	WatchSelection(now);
	WatchMessages();
	WatchBuilds(now);
	WatchNewUnits(now);
	WatchHarvesters(now);
	SampleHarvest(now);
}

static int SafeTick()
{
	__try { TickBody(); return 1; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

DEFINE_HOOK(0x55D360, RA2Access_MainLoop, 0x5)
{
	static int failures;
	if (!SafeTick() && failures++ < 20) Log("ERROR: exception in the tick");
	return 0;
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_ATTACH)
	{
		wchar_t path[MAX_PATH];
		GetModuleFileNameW(mod, path, MAX_PATH);
		modDir = path;
		modDir = modDir.substr(0, modDir.find_last_of(L'\\') + 1);
	}
	return TRUE;
}

#include <YRPP.h>
#include <HouseClass.h>
#include <TechnoClass.h>
#include <BuildingClass.h>
#include <UnitClass.h>
#include <InfantryClass.h>
#include <AircraftClass.h>
#include <MapClass.h>
#include <TacticalClass.h>
#include <SidebarClass.h>
#include <NetworkEvents.h>
#include <MessageListClass.h>
#include <ObjectClass.h>
int f() { return HouseClass::CurrentPlayer ? HouseClass::CurrentPlayer->Available_Money() : 0; }

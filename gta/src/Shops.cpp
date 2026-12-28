#include "Shops.h"

#include "Combat.h"
#include "Link.h"

#include "plugin.h"
#include "CGame.h"
#include "CMenuSystem.h"
#include "CPad.h"
#include "CPlayerPed.h"
#include "CStats.h"
#include "CWorld.h"
#include "eStats.h"
#include "game_sa/common.h"

namespace gtacraft::Shops
{
	namespace
	{
		// A meal: the money goes and CJ gets fatter (the restaurant scripts' INCREMENT_FLOAT_STAT),
		// one shortly after the other. Fat stops at its maximum: then the restaurant's interior
		// says it was a meal.
		constexpr float kPairSeconds = 2.0f;

		bool  primed = false;
		int   lastMoney = 0;
		float lastFat = 0.0f;
		int   spent = 0;          // paid in a menu, not yet matched to a meal
		float spentAge = 0.0f;
		float fatAge = -1.0f;     // < 0: no fat gained lately
		bool  wasMenu = false;
		bool  wasVomiting = false;

		// GTA's restaurant interiors (their area codes).
		std::int32_t Restaurant()
		{
			switch (CGame::currArea) {
			case 10: return proto::kFoodBurger;   // Burger Shot
			case 9:  return proto::kFoodChicken;  // Cluckin' Bell
			case 5:  return proto::kFoodPizza;    // Well Stacked Pizza
			default: return 0;
			}
		}
	}

	bool MenuOpen()
	{
		if (CMenuSystem::num_menus_in_use == 0 || !MenuNumber) {
			return false;
		}
		for (int i = 0; i < 2; ++i) {
			const tMenuPanel* panel = CMenuSystem::MenuInUse[i] ? MenuNumber[i] : nullptr;
			if (!panel) {
				continue;
			}
			for (int c = 0; c < 4; ++c) {
				if (panel->m_abColumnInteractive[c]) {
					return true;
				}
			}
		}
		return false;
	}

	bool ScriptHolds()
	{
		const CPad* pad = CPad::GetPad(0);
		return pad && pad->DisablePlayerControls != 0;
	}

	void PerFrame(CPlayerPed* a_player, bool a_mcInWorld, float a_delta)
	{
		const bool menu = MenuOpen();
		if (menu != wasMenu) {
			Log(menu ? "a shop's menu is up: GTA plays CJ (area %d)" : "the shop's menu is gone", CGame::currArea);
			wasMenu = menu;
		}
		if (menu || ScriptHolds()) {
			// The restaurants fill CJ's health up (to his real maximum, far under our pool) and the
			// barber's chair may knock it: none of that is a hit.
			Combat::IgnoreHurt(500);
		}
		if (!a_player) {
			primed = false;
			return;
		}
		// GTA's own vomiting (its restaurants, after too many meals): Minecraft's player throws up too.
		const bool vomiting = a_player->m_pRwClump && RpAnimBlendClumpGetAssociation(a_player->m_pRwClump, "EAT_Vomit_P");
		if (vomiting && !wasVomiting && a_mcInWorld && Link::Get().Valid()) {
			Link::Get().PushInput(proto::kInGameWeapon, proto::kGameVomit, 1);
			Log("CJ throws up: so does Minecraft's player");
		}
		wasVomiting = vomiting;
		const int   money = CWorld::Players[0].m_nMoney;
		const float fat = CStats::GetStatValue(STAT_FAT);
		if (!primed) {
			primed = true;
			lastMoney = money;
			lastFat = fat;
			return;
		}
		if (menu && money < lastMoney) {
			spent += lastMoney - money;
			spentAge = 0.0f;
		}
		if (fat > lastFat + 0.01f) {
			fatAge = 0.0f;
		}
		lastMoney = money;
		lastFat = fat;

		const std::int32_t restaurant = Restaurant();
		if (spent > 0 && (fatAge >= 0.0f || restaurant != 0)) {
			const int price = std::min(spent, 999);
			if (a_mcInWorld && Link::Get().Valid()) {
				Link::Get().PushInput(proto::kInGameWeapon, proto::kGameFood, restaurant * 1000 + price);
				Log("CJ bought a $%d meal (restaurant %d): Minecraft gives food", price, restaurant);
			}
			spent = 0;
			fatAge = -1.0f;
			return;
		}
		spentAge += a_delta;
		if (spent > 0 && spentAge > kPairSeconds) {
			spent = 0;  // clothes, a haircut, a tattoo: not food
		}
		if (fatAge >= 0.0f && (fatAge += a_delta) > kPairSeconds) {
			fatAge = -1.0f;
		}
	}
}

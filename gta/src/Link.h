// Shared memory with Minecraft (SkyCraft's Link.h). GTA creates the mapping, Minecraft opens it.
#pragma once

#include "Common.h"

namespace gtacraft
{
	class Link
	{
	public:
		static Link& Get();

		bool Create();
		bool Valid() const { return base_ != nullptr; }

		bool          McAlive() const;
		std::uint32_t McPid() const;
		void          Heartbeat();

		void WriteSkyState(const proto::SkyState& a_state);
		void WriteWaterGrid(const proto::WaterGrid& a_grid);
		bool ReadMcState(proto::McState& a_out) const;
		void PushInput(proto::InputType a_type, std::uint16_t a_code, std::int32_t a_a = 0, std::int32_t a_b = 0, std::int32_t a_c = 0);
		bool WriteCollision(proto::ColType a_type, const void* a_payload, std::uint32_t a_bytes);
		void WriteActors(const proto::ActorRecord* a_records, std::uint32_t a_count);
		bool PopEvent(proto::McEvent& a_out);
		bool ReadWorldEntities(proto::WorldEntities& a_out) const;
		// Calls a_fn(type, payload, bytes) for each pending render message, up to about a_maxBytes.
		void DrainRender(const std::function<void(std::uint32_t, const std::uint8_t*, std::uint32_t)>& a_fn, std::uint64_t a_maxBytes);

		bool                         AcquireOverlayFrame();
		void                         ResetOverlay();
		const std::uint8_t*          FrontPixels() const;
		const proto::OverlaySlotHdr* FrontHeader() const;

	private:
		template <class T>
		T* At(std::uint64_t a_offset) const
		{
			return reinterpret_cast<T*>(base_ + a_offset);
		}

		HANDLE        mapping_{ nullptr };
		std::uint8_t* base_{ nullptr };
		std::uint32_t overlayFront_{ 2 };
	};
}

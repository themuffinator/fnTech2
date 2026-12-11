/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include "nav_bsp_extract.hpp"
#include "nav_mesh.hpp"
#include "nav_types.hpp"
#include "nav_volume.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fntech2::bot {

/*
 * Complete navigable representation for a hull profile:
 *   - Ground polygon mesh (nodes 0 .. groundCount-1)
 *   - Sparse 3D VolumeNav (nodes groundCount .. totalNodes-1)
 *   - Synthesized off-mesh portals (doors, plats, teleports, ladders, pushers,
 *     water entries/exits, ballistically proven drops/jumps/barriers)
 *   - Precomputed WCC & SCC component IDs + condensation reachability bitset
 */
class NavGraph {
public:
    static constexpr uint32_t kCacheMagic = 0x564E4E46u; /* "FNNV" */
    static constexpr uint32_t kCacheVersion = 1u;
    static constexpr uint32_t kMaxExactSccBitset = 512u;

    void Clear();

    bool Build(const ExtractedBspGeometry &geom,
               const bot_world_bridge_t &bridge,
               NavHull hull);

    bool SaveToBytes(std::vector<uint8_t> &outCompressed) const;
    bool LoadFromBytes(const uint8_t *data, size_t size, uint64_t expectedHash);

    /* Bind entity-backed portals (doors/plats/triggers/buttons) to live edicts & update dynamic flags */
    void BindLiveEntities(const bot_world_bridge_t &bridge);
    void UpdateDynamicPortals(const bot_world_bridge_t &bridge);

    int32_t GroundNodeCount() const { return static_cast<int32_t>(ground_.polys.size()); }
    int32_t VolumeNodeCount() const { return static_cast<int32_t>(volume_.Cells().size()); }
    int32_t TotalNodeCount() const { return GroundNodeCount() + VolumeNodeCount(); }
    bool IsGroundNode(int32_t node) const { return node >= 0 && node < GroundNodeCount(); }
    bool IsVolumeNode(int32_t node) const {
        return node >= GroundNodeCount() && node < TotalNodeCount();
    }

    Vec3 NodePosition(int32_t node) const;
    int32_t FindNearestNode(const Vec3 &pos,
                            float radius,
                            float minHeight,
                            float maxHeight,
                            uint32_t pathFlags,
                            bool ignoreNodeFlags,
                            Vec3 *outPoint = nullptr) const;

    /* O(1) WCC + SCC directed reachability quick-reject before A* */
    bool CanPossiblyReach(int32_t fromNode, int32_t toNode) const;

    const NavGroundMesh &Ground() const { return ground_; }
    const NavVolumeGraph &Volume() const { return volume_; }
    const std::vector<NavPortal> &Portals() const { return portals_; }
    const std::vector<uint32_t> &NodePortalIndices() const { return nodePortalIndices_; }
    const std::vector<uint32_t> &WccIds() const { return wccId_; }
    const std::vector<uint32_t> &SccIds() const { return sccId_; }
    uint32_t WccCount() const { return wccCount_; }
    uint32_t SccCount() const { return sccCount_; }
    uint64_t GeometryHash() const { return geometryHash_; }
    bool Ready() const { return !ground_.Empty() || !volume_.Empty(); }

private:
    void SynthesizeEntityPortals(const ExtractedBspGeometry &geom,
                                 const bot_world_bridge_t &bridge);
    void SynthesizeLadderPortals(const ExtractedBspGeometry &geom);
    void SynthesizeBallisticPortals(const bot_world_bridge_t &bridge);
    void IndexPortalsOnNodes();
    void ComputeWccAndScc();

    NavHull                 hull_ = NavHull::Player;
    uint64_t                geometryHash_ = 0;
    NavGroundMesh           ground_;
    NavVolumeGraph          volume_;
    std::vector<NavPortal>  portals_;
    std::vector<uint32_t>   nodePortalIndices_; /* CSR indices into portals_ sorted by fromNode */

    std::vector<uint32_t>   wccId_;
    std::vector<uint32_t>   sccId_;
    uint32_t                wccCount_ = 0;
    uint32_t                sccCount_ = 0;

    /* Optional exact condensation-DAG reachability bitset when sccCount_ <= kMaxExactSccBitset */
    uint32_t                sccWordsPerRow_ = 0;
    std::vector<uint64_t>   sccReachBits_;
};

} // namespace fntech2::bot

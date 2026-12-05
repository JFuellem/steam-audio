//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//

#pragma once

#include <vector>

#include <phonon.h>

namespace SteamAudioFMOD {

// --------------------------------------------------------------------------------------------------------------------
// SphericalMesh
// --------------------------------------------------------------------------------------------------------------------

// Triangulates a set of measured directions (the convex hull of the unit vectors), so any direction can be
// expressed as barycentric weights of the three measurements around it. Directions use the HRTF frame:
// +x right, +y up, +z ahead.
class SphericalMesh
{
public:
    struct Weights
    {
        int indices[3];
        float weights[3];
        int numWeights;
        int face;               // -1 if the direction fell back to the nearest measurement.
    };

    // Normalizes the directions in place and builds the triangulation. Not real-time safe.
    void build(std::vector<IPLVector3>& directions);

    // Returns the face containing the direction, and the weights of its three vertices. Real-time safe.
    Weights lookup(const IPLVector3& direction) const;

    int numFaces() const { return static_cast<int>(mFaces.size()); }
    const int* faceVertices(int face) const { return mFaces[face].vertices; }

private:
    struct Face
    {
        int vertices[3];
        int neighbors[3];       // neighbors[i] shares the edge opposite vertices[i].
        IPLVector3 inverse[3];  // Rows of the inverse of the vertex matrix; dot with a direction gives weights.
    };

    static const int kNumSeedAzimuths = 72;
    static const int kNumSeedElevations = 37;

    std::vector<IPLVector3> mDirections;
    std::vector<Face> mFaces;
    std::vector<int> mSeeds;    // For each 5 degree cell, a face to start the lookup walk from.
};

}

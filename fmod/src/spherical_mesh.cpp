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

#include "spherical_mesh.h"

#include <cmath>
#include <cstdint>

#include <algorithm>
#include <limits>
#include <map>
#include <unordered_map>

namespace SteamAudioFMOD {

namespace {

// The hull is built in double precision: whether a point lies above a face is a topological decision, and
// measured grids have rings of nearly coplanar points where float rounding would pick different triangles on
// different CPUs.
struct Vector3d
{
    double x, y, z;
};

Vector3d operator-(const Vector3d& a, const Vector3d& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vector3d operator*(const Vector3d& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(const Vector3d& a, const Vector3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vector3d cross(const Vector3d& a, const Vector3d& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vector3d normalize(const Vector3d& a) { return a * (1.0 / sqrt(dot(a, a))); }
IPLVector3 toFloat(const Vector3d& a) { return {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z)}; }

float dot(const IPLVector3& a, const IPLVector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

uint64_t edgeKey(int a, int b)
{
    return (static_cast<uint64_t>(static_cast<uint32_t>(a)) << 32) | static_cast<uint32_t>(b);
}

// HRTF frame: azimuth in degrees, increasing to the left, and elevation in degrees.
IPLVector3 directionFromAngles(float azimuth, float elevation)
{
    const float kDegreesToRadians = 3.14159265358979323846f / 180.0f;
    auto cosElevation = cosf(elevation * kDegreesToRadians);
    return {-sinf(azimuth * kDegreesToRadians) * cosElevation,
            sinf(elevation * kDegreesToRadians),
            cosf(azimuth * kDegreesToRadians) * cosElevation};
}

// True if the horizon edges form one closed loop that visits each of its vertices once.
bool isSingleLoop(const std::map<std::pair<int, int>, int>& horizon)
{
    if (horizon.empty())
        return true;

    std::unordered_map<int, int> next;
    for (const auto& edge : horizon)
    {
        if (!next.emplace(edge.first.first, edge.first.second).second)
            return false;
    }

    auto start = horizon.begin()->first.first;
    auto vertex = start;
    size_t numSteps = 0;
    do
    {
        auto it = next.find(vertex);
        if (it == next.end())
            return false;

        vertex = it->second;
    } while (++numSteps < next.size() && vertex != start);

    return (vertex == start && numSteps == next.size());
}

struct HullFace
{
    int vertices[3];
    Vector3d normal;
    double offset;
};

}

// --------------------------------------------------------------------------------------------------------------------
// SphericalMesh
// --------------------------------------------------------------------------------------------------------------------

void SphericalMesh::build(std::vector<IPLVector3>& directions)
{
    mDirections.clear();
    mFaces.clear();
    mSeeds.clear();

    auto numPoints = static_cast<int>(directions.size());
    if (numPoints < 4)
        return;

    std::vector<Vector3d> points;
    points.reserve(directions.size());
    for (auto& direction : directions)
    {
        auto point = normalize({direction.x, direction.y, direction.z});
        points.push_back(point);
        direction = toFloat(point);
    }

    mDirections = directions;

    // Initial tetrahedron: two far apart points, the point farthest from their line, and the point farthest from
    // their plane.
    int a = 0, b = 0, c = 0, d = 0;
    auto best = -1.0;
    for (auto i = 1; i < numPoints; ++i)
    {
        auto delta = points[i] - points[a];
        auto value = dot(delta, delta);
        if (value > best + 1e-12)
        {
            best = value;
            b = i;
        }
    }

    best = -1.0;
    for (auto i = 0; i < numPoints; ++i)
    {
        auto normal = cross(points[b] - points[a], points[i] - points[a]);
        auto value = dot(normal, normal);
        if (value > best + 1e-12)
        {
            best = value;
            c = i;
        }
    }

    if (best < 1e-12)
        return;

    auto plane = normalize(cross(points[b] - points[a], points[c] - points[a]));
    best = -1.0;
    for (auto i = 0; i < numPoints; ++i)
    {
        auto value = fabs(dot(plane, points[i] - points[a]));
        if (value > best + 1e-12)
        {
            best = value;
            d = i;
        }
    }

    if (best < 1e-6)
        return;

    Vector3d inside{};
    for (auto i : {a, b, c, d})
    {
        inside.x += points[i].x * 0.25;
        inside.y += points[i].y * 0.25;
        inside.z += points[i].z * 0.25;
    }

    std::vector<HullFace> hull;
    auto addFace = [&](int i, int j, int k)
    {
        auto normal = normalize(cross(points[j] - points[i], points[k] - points[i]));
        if (dot(normal, inside - points[i]) > 0.0)
        {
            std::swap(j, k);
            normal = normal * -1.0;
        }
        hull.push_back({{i, j, k}, normal, dot(normal, points[i])});
    };

    addFace(a, b, c);
    addFace(a, d, b);
    addFace(a, c, d);
    addFace(b, d, c);

    std::vector<int> visible;
    std::map<std::pair<int, int>, int> horizon;
    auto collectHorizon = [&]()
    {
        horizon.clear();
        for (auto f : visible)
        {
            for (auto e = 0; e < 3; ++e)
            {
                auto x = hull[f].vertices[e];
                auto y = hull[f].vertices[(e + 1) % 3];
                auto reverse = horizon.find({y, x});
                if (reverse != horizon.end())
                    horizon.erase(reverse);
                else
                    horizon[{x, y}] = 1;
            }
        }
    };

    // On a nearly coplanar ring, faces can land on both sides of the visibility tolerance, so the visible faces
    // need not form a disk, and coning such a region glues overlapping faces onto the hull. In that case, keep the
    // visible faces connected to the most visible one, and the remaining faces connected to the least visible one.
    // Only faces whose plane passes within `floor` of the point are considered; if that cuts off a hole, all faces
    // are considered.
    std::vector<double> distances;
    auto makeDisk = [&](int p, double floor)
    {
        distances.resize(hull.size());
        for (auto f = 0u; f < hull.size(); ++f)
        {
            distances[f] = dot(hull[f].normal, points[p]) - hull[f].offset;
        }

        std::unordered_map<uint64_t, int> owners;
        for (auto f = 0u; f < hull.size(); ++f)
        {
            if (distances[f] <= floor)
                continue;

            for (auto e = 0; e < 3; ++e)
            {
                owners[edgeKey(hull[f].vertices[e], hull[f].vertices[(e + 1) % 3])] = static_cast<int>(f);
            }
        }

        auto most = static_cast<int>(std::max_element(distances.begin(), distances.end()) - distances.begin());
        auto least = static_cast<int>(std::min_element(distances.begin(), distances.end()) - distances.begin());

        std::vector<char> labels(hull.size(), 0);
        std::vector<int> stack;
        auto flood = [&](int seed, char label, bool visibleOnly)
        {
            labels[seed] = label;
            stack.push_back(seed);
            while (!stack.empty())
            {
                auto f = stack.back();
                stack.pop_back();

                for (auto e = 0; e < 3; ++e)
                {
                    auto across = owners.find(edgeKey(hull[f].vertices[(e + 1) % 3], hull[f].vertices[e]));
                    if (across == owners.end())
                        continue;

                    auto g = across->second;
                    if (!labels[g] && (!visibleOnly || distances[g] > 1e-7))
                    {
                        labels[g] = label;
                        stack.push_back(g);
                    }
                }
            }
        };

        flood(most, 1, true);

        if (distances[least] > floor && !labels[least])
            flood(least, 2, false);

        for (auto f = 0u; f < hull.size(); ++f)
        {
            if (distances[f] <= floor || labels[f])
                continue;

            for (auto e = 0; e < 3; ++e)
            {
                if (!owners.count(edgeKey(hull[f].vertices[(e + 1) % 3], hull[f].vertices[e])))
                {
                    flood(static_cast<int>(f), 2, false);
                    break;
                }
            }
        }

        visible.clear();
        for (auto f = 0u; f < hull.size(); ++f)
        {
            if (distances[f] > floor && labels[f] != 2)
                visible.push_back(static_cast<int>(f));
        }
    };

    for (auto p = 0; p < numPoints; ++p)
    {
        if (p == a || p == b || p == c || p == d)
            continue;

        visible.clear();
        for (auto f = 0u; f < hull.size(); ++f)
        {
            if (dot(hull[f].normal, points[p]) - hull[f].offset > 1e-7)
                visible.push_back(static_cast<int>(f));
        }

        collectHorizon();
        if (!isSingleLoop(horizon))
        {
            makeDisk(p, -1e-3);
            collectHorizon();

            if (!isSingleLoop(horizon))
            {
                makeDisk(p, -std::numeric_limits<double>::infinity());
                collectHorizon();
            }
        }

        if (visible.empty())
            continue;

        // Removing faces in place keeps the order of the others, which decides ties at runtime.
        auto kept = static_cast<size_t>(visible.front());
        auto next = 0u;
        for (auto f = kept; f < hull.size(); ++f)
        {
            if (next < visible.size() && static_cast<size_t>(visible[next]) == f)
            {
                ++next;
                continue;
            }

            hull[kept++] = hull[f];
        }
        hull.resize(kept);

        for (const auto& edge : horizon)
        {
            addFace(edge.first.first, edge.first.second, p);
        }
    }

    for (const auto& hullFace : hull)
    {
        if (hullFace.offset <= 1e-6)
            continue;

        auto x = points[hullFace.vertices[0]];
        auto y = points[hullFace.vertices[1]];
        auto z = points[hullFace.vertices[2]];
        auto determinant = dot(x, cross(y, z));
        if (fabs(determinant) < 1e-8)
            continue;

        Face face{};
        for (auto i = 0; i < 3; ++i)
        {
            face.vertices[i] = hullFace.vertices[i];
            face.neighbors[i] = -1;
        }
        face.inverse[0] = toFloat(cross(y, z) * (1.0 / determinant));
        face.inverse[1] = toFloat(cross(z, x) * (1.0 / determinant));
        face.inverse[2] = toFloat(cross(x, y) * (1.0 / determinant));
        mFaces.push_back(face);
    }

    std::map<std::pair<int, int>, std::pair<int, int>> edges;
    for (auto i = 0; i < static_cast<int>(mFaces.size()); ++i)
    {
        for (auto e = 0; e < 3; ++e)
        {
            auto x = mFaces[i].vertices[(e + 1) % 3];
            auto y = mFaces[i].vertices[(e + 2) % 3];
            auto key = std::minmax(x, y);

            auto other = edges.find(key);
            if (other != edges.end())
            {
                mFaces[i].neighbors[e] = other->second.first;
                mFaces[other->second.first].neighbors[other->second.second] = i;
            }
            else
            {
                edges[key] = {i, e};
            }
        }
    }

    // A seed is the face whose weights are least negative at the center of each 5 degree cell.
    mSeeds.assign(kNumSeedAzimuths * kNumSeedElevations, 0);
    for (auto el = 0; el < kNumSeedElevations; ++el)
    {
        for (auto az = 0; az < kNumSeedAzimuths; ++az)
        {
            auto q = directionFromAngles(az * 5.0f, -90.0f + el * 5.0f);
            auto score = -1e30f;
            for (auto f = 0; f < static_cast<int>(mFaces.size()); ++f)
            {
                auto value = std::min({dot(mFaces[f].inverse[0], q), dot(mFaces[f].inverse[1], q), dot(mFaces[f].inverse[2], q)});
                if (value > score)
                {
                    score = value;
                    mSeeds[el * kNumSeedAzimuths + az] = f;
                }
            }
        }
    }
}

SphericalMesh::Weights SphericalMesh::lookup(const IPLVector3& direction) const
{
    Weights result{};
    result.weights[0] = 1.0f;
    result.numWeights = 1;
    result.face = -1;

    if (mDirections.empty())
        return result;

    auto q = direction;
    auto length = sqrtf(dot(q, q));
    q = {q.x / length, q.y / length, q.z / length};
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z))
        q = {0.0f, 0.0f, 1.0f};

    auto weightsInFace = [&](int f, float* w)
    {
        for (auto i = 0; i < 3; ++i)
        {
            w[i] = dot(mFaces[f].inverse[i], q);
        }
    };

    auto useFace = [&](int f, float* w)
    {
        auto total = 0.0f;
        for (auto i = 0; i < 3; ++i)
        {
            w[i] = std::max(w[i], 0.0f);
            total += w[i];
        }

        if (total <= 0.0f)
            return false;

        result.numWeights = 3;
        result.face = f;
        for (auto i = 0; i < 3; ++i)
        {
            result.indices[i] = mFaces[f].vertices[i];
            result.weights[i] = w[i] / total;
        }
        return true;
    };

    if (!mFaces.empty())
    {
        const float kRadiansToDegrees = 180.0f / 3.14159265358979323846f;
        auto azimuth = atan2f(-q.x, q.z) * kRadiansToDegrees;
        if (azimuth < 0.0f)
            azimuth += 360.0f;
        auto elevation = asinf(std::min(std::max(q.y, -1.0f), 1.0f)) * kRadiansToDegrees;

        auto azimuthIndex = static_cast<int>(azimuth / 5.0f) % kNumSeedAzimuths;
        auto elevationIndex = std::max(0, std::min(kNumSeedElevations - 1, static_cast<int>((elevation + 90.0f) / 5.0f)));

        // Walk towards the direction across the edge with the most negative weight. Unusual gaps fall back to
        // checking every face.
        auto f = mSeeds[elevationIndex * kNumSeedAzimuths + azimuthIndex];
        for (auto step = 0; step < 32 && f >= 0; ++step)
        {
            float w[3];
            weightsInFace(f, w);

            auto edge = (w[0] < w[1]) ? 0 : 1;
            if (w[2] < w[edge])
                edge = 2;

            if (w[edge] >= -1e-5f && useFace(f, w))
                return result;

            f = mFaces[f].neighbors[edge];
        }

        for (auto i = 0; i < static_cast<int>(mFaces.size()); ++i)
        {
            float w[3];
            weightsInFace(i, w);

            if (std::min({w[0], w[1], w[2]}) < -1e-5f)
                continue;

            if (useFace(i, w))
                return result;
        }
    }

    auto nearest = 0;
    auto bestScore = -2.0f;
    for (auto i = 0; i < static_cast<int>(mDirections.size()); ++i)
    {
        auto score = dot(q, mDirections[i]);
        if (score > bestScore)
        {
            bestScore = score;
            nearest = i;
        }
    }

    result.indices[0] = nearest;
    return result;
}

}

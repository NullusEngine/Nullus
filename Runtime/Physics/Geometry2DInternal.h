#pragma once
#include "Geometry2D.h"

namespace NLS::Physics
{
bool ValidContour2D(std::span<const Maths::Vector2> points,std::string& error);
bool ConvexPiece2D(const std::vector<Maths::Vector2>& points);
void MergeConvexPieces2D(std::vector<std::vector<Maths::Vector2>>& pieces);
}

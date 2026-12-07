#ifndef __RCBOT_TEST_STUB_VECTOR_H__
#define __RCBOT_TEST_STUB_VECTOR_H__

#include <cmath>

// Minimal SDK-free Vector stub for standalone offline unit tests that include
// production headers referencing Valve's "vector.h".
class Vector
{
public:
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;

	Vector() = default;
	Vector(const float px, const float py, const float pz) : x(px), y(py), z(pz) {}

	Vector operator+(const Vector& other) const
	{
		return Vector(x + other.x, y + other.y, z + other.z);
	}

	Vector operator-(const Vector& other) const
	{
		return Vector(x - other.x, y - other.y, z - other.z);
	}

	float LengthSqr() const
	{
		return x * x + y * y + z * z;
	}

	float Length() const
	{
		return std::sqrt(LengthSqr());
	}

	bool operator==(const Vector& other) const
	{
		return x == other.x && y == other.y && z == other.z;
	}

	bool operator!=(const Vector& other) const
	{
		return !(*this == other);
	}
};

#endif // __RCBOT_TEST_STUB_VECTOR_H__

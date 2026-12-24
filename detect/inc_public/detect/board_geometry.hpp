#pragma once

#include <opencv2/core.hpp>
#include <array>

namespace board
{
using Point = cv::Point2d;
using Matrix = cv::Matx33d;
inline const Point center(360,360), origin(640,360);
inline const Matrix normalize(1./640,0,-1, 0,1./640,-360./640, 0,0,1);
inline const Matrix scoring(290,0,360, 0,290,360, 0,0,1);

Point project(const Matrix& m, Point p);
Matrix rotation(double angle);

// k acts on normalized RAW coordinates, before the projective transform.
// It is not a coefficient for cv::undistort.
struct Model
{
    Matrix A = Matrix::eye();
    double k = 0;
    Point forward(Point raw, double scale=290) const;
    Point source(Point q, double scale=290) const;
    void validate() const;
    // Padded 896 field. Each output pixel stores a native camera coordinate.
    cv::Mat locatorMap() const;
    cv::Mat map(double scale=290, cv::Mat* footprint=nullptr) const;
};
using Models = std::array<Model,3>;
using Maps = std::array<cv::Mat,3>;
Maps prepare(const Models& models);
}

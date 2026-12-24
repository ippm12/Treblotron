#include "dart/dart_board_geometry.hpp"
#include "detect/board_geometry.hpp"
#include <cmath>
#include <stdexcept>

namespace board
{
Point project(const Matrix& m, Point p)
{
    const auto v = m*cv::Vec3d(p.x,p.y,1);
    return {v[0]/v[2],v[1]/v[2]};
}

Matrix rotation(double a)
{
    return {cos(a),-sin(a),0, sin(a),cos(a),0, 0,0,1};
}

Point Model::forward(Point p, double scale) const
{
    const Point x = (p-origin)/640.;
    return center + scale*project(A,x*(1+k*x.dot(x)));
}

static Point inverse(const Matrix& inv, double k, Point q)
{
    if((inv(2,0)*q.x+inv(2,1)*q.y+inv(2,2))*inv(2,2)<=0)
        return {NAN,NAN};
    const Point u = project(inv,q);
    double t = 1;
    if(k!=0)
    {
        const double b = k*u.dot(u);
        for(int i=0; i<5; ++i)
        {
            const double slope = 1+3*b*t*t;
            if(slope<=0) return {NAN,NAN};
            t -= (t+b*t*t*t-1)/slope;
        }
        if(std::abs(t+b*t*t*t-1)>1e-7) return {NAN,NAN};
    }
    return origin+640*t*u;
}

Point Model::source(Point q, double scale) const
{
    return inverse(A.inv(),k,(q-center)/scale);
}

void Model::validate() const
{
    Matrix inv;
    if(!cv::checkRange(A) || A(2,2)!=1 || !std::isfinite(k) || std::abs(k)>.5 ||
       1+3*k*(1+360.*360/(640*640))<=0 ||
       cv::invert(A,inv,cv::DECOMP_SVD)<1e-7 || cv::determinant(A)<=0)
        throw std::runtime_error("Singular, mirrored or folded board geometry");
    for(int i=0; i<180; ++i)
    {
        const double a = i*CV_PI/90;
        for(double r : {0.,DartBoardGeometry::Template::TRIPLE_CENTRE,DartBoardGeometry::Template::DOUBLE_OUTER})
        {
            const Point b(r*cos(a),r*sin(a));
            const Point p = inverse(inv,k,b);
            if(!(p.x>=1 && p.y>=1 && p.x<1279 && p.y<719 &&
                 cv::norm(forward(p)-center-290*b)<.01))
                throw std::runtime_error("Scoring face clipped or unstable inverse");
        }
    }
}

cv::Mat Model::map(double scale, cv::Mat* footprint) const
{
    const Matrix inv = A.inv();
    cv::Mat out(720,720,CV_32FC2);
    if(footprint) footprint->create(720,720,CV_8U);
    for(int y=0; y<720; ++y)
    {
        auto row = out.ptr<cv::Point2f>(y);
        for(int x=0; x<720; ++x)
        {
            const Point p = inverse(inv,k,(Point(x,y)-center)/scale);
            const bool valid = p.x>=0 && p.x<=1279 && p.y>=0 && p.y<=719;
            if(footprint) footprint->at<uchar>(y,x) = valid ? 255 : 0;
            row[x] = valid ? cv::Point2f(p) : cv::Point2f(-1,-1);
        }
    }
    return out;
}

cv::Mat Model::locatorMap() const
{
    const Matrix inv = A.inv();
    cv::Mat out(720,720,CV_32FC2);
    for(int y=0; y<720; ++y)
    {
        auto row = out.ptr<cv::Point2f>(y);
        for(int x=0; x<720; ++x)
        {
            const Point q = (Point(x,y)+Point(.5,.5))*(896./720.)-Point(88.5,88.5);
            const Point p = inverse(inv,k,(q-center)/290.);
            row[x] = cv::Point2f(p);
        }
    }
    return out;
}

Maps prepare(const Models& models)
{
    Maps maps;
    for(size_t i=0; i<models.size(); ++i)
    {
        models[i].validate();
        maps[i] = models[i].map();
    }
    return maps;
}
}

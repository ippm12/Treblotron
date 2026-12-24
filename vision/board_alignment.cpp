#include "dart/dart_board_geometry.hpp"
#include "vision/board_alignment.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace alignment
{
namespace T = DartBoardGeometry::Template;
namespace
{
constexpr double deg = CV_PI / 180;
Point direction(double a) { return {cos(a),sin(a)}; }

void require(bool ok, const char* message)
{
    if(!ok) throw std::runtime_error(message);
}

double median(std::vector<double> data)
{
    if(data.empty()) return INFINITY;
    std::sort(data.begin(),data.end());
    return (data[data.size()/2]+data[(data.size()-1)/2])*.5;
}

cv::Mat gray(const cv::Mat& bgr)
{
    cv::Mat result;
    cv::cvtColor(bgr,result,cv::COLOR_BGR2GRAY);
    return result;
}

cv::Mat sample(const cv::Mat& image, const cv::Mat& coords)
{
    cv::Mat out;
    cv::remap(image,out,coords,cv::noArray(),cv::INTER_LINEAR,cv::BORDER_CONSTANT);
    return out;
}

cv::Mat circles(const cv::Mat& image, Matrix inv, const std::vector<double>& radii, int count)
{
    cv::Mat coords(static_cast<int>(radii.size()),count,CV_32FC2);
    for(int i=0; i<count; ++i)
    {
        Point unit = direction(i*2*CV_PI/count);
        for(int j=0; j<coords.rows; ++j)
            coords.at<cv::Point2f>(j,i) = project(inv,radii[j]*unit);
    }
    return sample(image,coords);
}

Matrix initial(const cv::Mat& raw)
{
    require(raw.type()==CV_8UC3 && raw.size()==cv::Size(1280,720),"Need a native 1280 x 720 image");
    auto light = gray(raw);
    auto mask = [&](int channel) {
        cv::Mat color;
        cv::extractChannel(raw,color,channel);
        cv::subtract(color,light,color); // saturated uint8 difference
        cv::threshold(color,color,0,255,cv::THRESH_BINARY | cv::THRESH_OTSU);
        return color;
    };
    cv::Mat red = mask(2), bands = red | mask(1);
    bands.rowRange(0,5).setTo(0);
    bands.rowRange(715,720).setTo(0);
    bands.colRange(0,5).setTo(0);
    bands.colRange(1275,1280).setTo(0);
    cv::morphologyEx(bands,bands,cv::MORPH_CLOSE,cv::getStructuringElement(cv::MORPH_ELLIPSE,{15,15}));
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(bands,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    auto largest = std::max_element(contours.begin(),contours.end(),[](const auto& a,const auto& b){
        return cv::contourArea(a)<cv::contourArea(b);
    });
    require(largest!=contours.end() && largest->size()>=5,"No colored board ellipse");
    auto ellipse = cv::fitEllipse(*largest);
    Point E = ellipse.center;
    const double w=ellipse.size.width, h=ellipse.size.height, D=std::max(w,h);
    require(D>140 && D<1400 && std::min(w,h)>55,"Check framing and red/green lighting");
    cv::Mat labels, stats, centroids;
    int num = cv::connectedComponentsWithStats(red,labels,stats,centroids);
    double closest = .18*D;
    std::optional<Point> bull;
    for(int i=1; i<num; ++i)
    {
        const auto* stat = stats.ptr<int>(i);
        Point c(centroids.at<double>(i,0),centroids.at<double>(i,1));
        const double distance = cv::norm(c-E);
        if(distance<closest && stat[4]>12 && stat[4]<.004*D*D && std::max(stat[2],stat[3])<.1*D)
        {
            closest = distance;
            bull = c;
        }
    }
    require(bull.has_value(),"Red bull obscured or too faint");
    Matrix B = Matrix(2/w,0,0, 0,2/h,0, 0,0,1)*rotation(-ellipse.angle*deg)*
               Matrix(1,0,-E.x, 0,1,-E.y, 0,0,1);
    Point v = project(B,*bull);
    require(cv::norm(v)<=.65,"Bull too far from ellipse center");
    double g=1/sqrt(1-v.dot(v)), b=g*g/(1+g);
    Matrix P = Matrix(1+b*v.x*v.x,b*v.x*v.y,-g*v.x,
                      b*v.x*v.y,1+b*v.y*v.y,-g*v.y,-g*v.x,-g*v.y,g)*B;
    Matrix best;
    double high = -1;
    for(double s : {.6,.625,.65,.94,.97,1.,1.03})
    {
        Matrix scaled = Matrix(s,0,0, 0,s,0, 0,0,1)*P;
        // A single sample can sit inside a 10 mm band at several scales.
        // Probe both flanks so a scale near the edge loses to a centred fit.
        constexpr double flank = .65*T::HALF_BAND;
        auto colors = circles(raw,scaled.inv(),
            {T::TRIPLE_CENTRE-flank,T::TRIPLE_CENTRE,T::TRIPLE_CENTRE+flank,
             T::DOUBLE_CENTRE-flank,T::DOUBLE_CENTRE,T::DOUBLE_CENTRE+flank},720);
        double score = 0;
        for(auto p : cv::Mat_<cv::Vec3b>(colors))
            score += std::clamp(std::abs(p[2]-p[1])-13,0,55);
        score /= 3; // same two-ring contrast threshold
        if(score>high) { high=score; best=scaled; }
    }
    require(high>1440*6,"Colored rings too weak");
    auto samples = circles(light,best.inv(),{90./290,120./290,140./290,210./290,230./290,250./290},720);
    Point harmonic;
    for(int i=0; i<720; ++i)
    {
        std::vector<double> column;
        for(int j=0; j<6; ++j) column.push_back(samples.at<uchar>(j,i));
        harmonic -= median(column)*direction(i*CV_PI/36);
    }
    require(cv::norm(harmonic)>720*10,"Weak sector contrast or excessive glare");
    double dark = atan2(harmonic.y,harmonic.x)/10;
    return rotation(-CV_PI/2-dark)*best;
}

struct Observation
{
    Point e,n,x;
    double offset;
    int index;
};

std::vector<Observation> measure(const cv::Mat& image)
{
    // Precompute both families' sampling grids once. Indices remain stable
    // even when individual profiles fail the support or contrast tests.
    struct Grid
    {
        cv::Mat edges=cv::Mat(300,41,CV_32FC2), bands=cv::Mat(160,61,CV_32FC2);
        std::array<Observation,460> points;
        Grid()
        {
            int i=0;
            auto add = [&](double r,double a,Point n) {
                Point e=center+r*direction(a);
                points[i]={e,n,{},0,i};
                auto& grid = i<300 ? edges : bands;
                auto row = grid.ptr<cv::Point2f>(i<300 ? i : i-300);
                for(int j=0; j<grid.cols; ++j) row[j]=e+(.5*(j-grid.cols/2))*n;
                ++i;
            };
            for(int r : {80,90,100,110,120,130,140,150,200,210,220,230,240,250,260})
                for(int j=0; j<20; ++j)
                {
                    const double a=(279+18*j)*deg;
                    add(r,a,(j%2 ? -1 : 1)*Point(-sin(a),cos(a)));
                }
            for(double r : {T::SCALE_PX*T::TRIPLE_CENTRE,T::SCALE_PX*T::DOUBLE_CENTRE})
                for(int j=0; j<20; ++j)
                    for(int offset : {-5,-2,2,5})
                    {
                        double a=(270+18*j+offset)*deg;
                        add(r,a,direction(a));
                    }
        }
    };
    static const Grid grid;
    auto edges = sample(gray(image),grid.edges);
    auto bands = sample(image,grid.bands);
    std::vector<Observation> result;
    for(auto obs : grid.points)
    {
        if(obs.index<300)
        {
            auto row=edges.ptr<uchar>(obs.index);
            double lo=median(std::vector<double>(row,row+6));
            double hi=median(std::vector<double>(row+35,row+41));
            if(hi-lo<=80) continue;
            double mid=(lo+hi)/2;
            int j=0;
            while(j<41 && row[j]<mid) ++j;
            j=std::clamp(j,1,40);
            obs.offset=.5*j-10-.5*(row[j]-mid)/(row[j]-row[j-1]+1e-6);
            if(std::abs(obs.offset)>=7.5) continue;
        }
        else
        {
            int i=obs.index-300;
            auto row=bands.ptr<cv::Vec3b>(i);
            auto value=[&](int j){ return (row[j][2]-row[j][1])*((i/4)%2 ? -1 : 1); };
            std::vector<double> ends;
            for(int j=0;j<6;++j) { ends.push_back(value(j)); ends.push_back(value(60-j)); }
            double base=median(ends), total=0, moment=0;
            for(int j=0; j<61; ++j)
            {
                double weight=std::max(0.,value(j)-base-12);
                total+=weight;
                moment+=weight*(.5*j-15);
            }
            obs.offset=moment/(total+1e-5);
            if(total<=350 || std::abs(obs.offset)>=7) continue;
        }
        result.push_back(obs);
    }
    return result;
}

// Damped Gauss-Newton on frozen raw observations. Analytic Jacobian of
// n dot (forward(x)-e), with the soft-L1 weight applied to each row.
double objective(const Model& model, const std::vector<Observation>& points,
                 cv::Mat& normal, cv::Mat& rhs)
{
    normal.setTo(0);
    rhs.setTo(0);
    double cost=0;
    auto accumulate=[&](double f, const double* row) {
        double loss=std::hypot(1.,f/1.5);
        cost+=2.25*(loss-1);
        for(int j=0; j<normal.rows; ++j)
        {
            auto n=normal.ptr<double>(j);
            double w=row[j]/loss;
            for(int m=0; m<normal.cols; ++m) n[m]+=w*row[m];
            rhs.at<double>(j)-=w*f;
        }
    };
    for(auto& p : points)
    {
        double r2=p.x.dot(p.x);
        Point u=p.x*(1+model.k*r2);
        auto v=model.A*cv::Vec3d(u.x,u.y,1);
        const double a=290/v[2], b=a*p.n.x, c=a*p.n.y, d=-(b*v[0]+c*v[1])/v[2];
        auto du=model.A*cv::Vec3d(p.x.x*r2,p.x.y*r2,0);
        const double row[]={b*u.x,b*u.y,b,c*u.x,c*u.y,c,d*u.x,d*u.y,b*du[0]+c*du[1]+d*du[2]};
        accumulate(p.n.dot(center-p.e)+b*v[0]+c*v[1],row);
    }
    if(normal.rows==9)
    {
        const double row[]={0,0,0,0,0,0,0,0,30};
        accumulate(30*model.k,row);
    }
    return cost;
}

Quality refine(Model& model, const cv::Mat& image, bool radial, bool finalPass)
{
    auto points=measure(image);
    Quality q;
    std::set<int> sectors,inner,outer;
    for(auto& p : points)
    {
        if(p.index<300) { ++q.boundaries; sectors.insert(p.index%20); }
        else if(p.index<380) { ++q.triple; inner.insert((p.index-300)/4); }
        else { ++q.doubles; outer.insert((p.index-380)/4); }
        p.x=(model.source(p.e+p.offset*p.n)-origin)/640.;
    }
    q.sectors=static_cast<int>(sectors.size());
    // Early observations can be biased to one side while correcting a poor
    // ellipse. Demand distributed support on the final pass.
    require(q.boundaries>=50 && q.sectors>=9 && q.triple>=10 && q.doubles>=10,
            "Insufficient wire or ring support. Clear the board and check focus");
    if(finalPass)
        require(q.boundaries>=100 && q.sectors>=16 && q.triple>=32 && q.doubles>=32 &&
                inner.size()>=13 && outer.size()>=13,"Incomplete final board coverage");
    int n=radial ? 9 : 8;
    cv::Mat lhs(n,n,CV_64F),rhs(n,1,CV_64F),step;
    double damping=.0001;
    double cost=objective(model,points,lhs,rhs);
    require(std::isfinite(cost) && cv::SVD(lhs).w.at<double>(n-1)>1e-6,"Degenerate fit");
    for(int i=0; i<24; ++i)
    {
        ++q.iterations;
        auto system=lhs.clone();
        for(int j=0; j<n; ++j) system.at<double>(j,j)*=1+damping;
        require(cv::solve(system,rhs,step,cv::DECOMP_CHOLESKY),"Unstable fit");
        Model proposed=model;
        for(int j=0; j<8; ++j) proposed.A.val[j]+=step.at<double>(j);
        if(radial) proposed.k+=step.at<double>(8);
        cv::Mat trial(n,n,CV_64F), vector(n,1,CV_64F);
        double next=objective(proposed,points,trial,vector);
        if(next<=cost)
        {
            model=proposed;
            lhs=trial;
            rhs=vector;
            damping*=.4;
            if(cost-next<1e-7*(1+cost)) break;
            cost=next;
        }
        else damping*=10;
    }
    std::vector<double> errors;
    for(auto& p : points) errors.push_back(std::abs(p.n.dot(model.forward(origin+640*p.x)-p.e)));
    q.residual=median(errors);
    require(q.residual<3.5,"High fit residual");
    return q;
}

void updatePreview(Candidate& result, const Images& raw, int i)
{
    auto& fit=result.rig[i];
    result.preview[i]=sample(raw[i],fit.model.map(256,&result.coverage[i]));
    fit.descriptor=descriptor(result.preview[i],result.coverage[i]);
}

Fit solve(const cv::Mat& raw, Model model, bool warm)
{
    Fit fit;
    for(int pass=0; pass<4; ++pass)
    {
        cv::Mat image;
        if(warm) image=sample(raw,model.map());
        else cv::warpPerspective(raw,image,scoring*model.A*normalize,{720,720});
        fit.passes.push_back(refine(model,image,warm || pass==3,pass==3));
    }
    model.validate();
    fit.model=model;
    require(fit.passes.back().residual<2.2,"Residual too high. Check board lighting");
    return fit;
}
} // namespace

cv::Mat descriptor(const cv::Mat& preview, const cv::Mat& coverage)
{
    Matrix offset(1,0,360,0,1,360,0,0,1);
    std::vector<double> radii;
    for(int i=269;i<=295;i+=2) radii.push_back(i);
    auto valid=circles(coverage,offset,radii,1000);
    require(cv::mean(valid)[0]>245,"Number band clipped. Reframe the board");
    auto strip=circles(gray(preview),offset,radii,1000);
    cv::Mat features, smooth;
    strip.convertTo(features,CV_32F);
    cv::GaussianBlur(features,smooth,{},12);
    features-=smooth;
    double energy=cv::norm(features);
    require(energy>5*sqrt(features.total()),"Number band is blank or blurred");
    return features/energy;
}

Match match(const cv::Mat& reference, const cv::Mat& other)
{
    double best=-2, second=-2;
    int shift=0;
    cv::Mat doubled;
    cv::hconcat(other,other,doubled);
    for(int i=0; i<10; ++i)
    {
        double score=reference.dot(doubled.colRange(i*100,i*100+1000));
        if(score>best) { second=best; best=score; shift=i; }
        else second=std::max(second,score);
    }
    return {shift,best,best-second};
}

static bool strong(Match score) { return score.score>.24 && score.margin>.10; }

int clickShift(const cv::Mat& preview, Point click)
{
    Point d=click-center;
    double r=cv::norm(d);
    double a=atan2(d.y,d.x)+CV_PI/2;
    int m=static_cast<int>(std::round(a*5/CV_PI));
    require(((r>65 && r<142) || (r>170 && r<236)) && std::abs(a-m*CV_PI/5)<7*deg &&
            cv::mean(gray(preview)(cv::Rect(cvRound(click.x)-3,cvRound(click.y)-3,7,7)))[0]<130,
            "Click inside the dark single 20, away from wires and rings");
    return (m+10)%10;
}

Models models(const Rig& rig)
{
    return {rig[0].model,rig[1].model,rig[2].model};
}

Images render(const Images& raw, const Rig& rig, double scale)
{
    Images views;
    for(int i=0; i<3; ++i) views[i]=sample(raw[i],rig[i].model.map(scale));
    return views;
}

std::array<double,2> disagreement(const Images& aligned)
{
    std::vector<double> offsets[460], errors[2];
    for(auto& image : aligned)
        for(const auto& p : measure(image))
        {
            for(double other : offsets[p.index]) errors[p.index>=300].push_back(std::abs(other-p.offset));
            offsets[p.index].push_back(p.offset);
        }
    return {median(errors[0]),median(errors[1])};
}

static Match compare(const cv::Mat& reference,const cv::Mat& other)
{
    auto score=match(reference,other);
    cv::Mat reflected;
    cv::flip(other,reflected,1);
    require(match(reference,reflected).score<score.score-.03,"Possible mirrored stream or ambiguous number band");
    require(strong(score),"Ambiguous numbers. Check lighting and framing");
    return score;
}

void orient(Candidate& result, const Images& raw, int shift)
{
    // Work on a copy so retrying a click cannot accumulate rotations.
    Candidate copy=result;
    copy.coverage={};
    copy.rig[0].model.A=rotation(-shift*CV_PI/5)*copy.rig[0].model.A;
    updatePreview(copy,raw,0);
    for(int i=1; i<3; ++i)
    {
        auto& f=copy.rig[i];
        try
        {
            auto score=compare(copy.rig[0].descriptor,f.descriptor);
            f.margin=score.margin;
            f.correlation=score.score;
            f.model.A=rotation(-score.shift*CV_PI/5)*f.model.A;
            updatePreview(copy,raw,i);
        }
        catch(const std::exception& e) { throw std::runtime_error("Camera "+std::to_string(i)+" / "+e.what()); }
    }
    auto errors=disagreement(render(raw,copy.rig,290));
    require(errors[0]<3 && errors[1]<3,"Camera disagreement. Clear the board and retry");
    copy.oriented=true;
    copy.reason.clear();
    result=std::move(copy);
}

static double movement(const Model& previous, const Model& current)
{
    double maximum=0;
    for(int j=0; j<20; ++j)
    {
        Point q=center+T::DOUBLE_OUTER_PX*direction(j*18*deg);
        maximum=std::max(maximum,cv::norm(current.forward(previous.source(q))-q));
    }
    return maximum;
}

Candidate fit(const Images& raw, const Ids& ids, const Rig* prior, const std::function<void(int)>& progress)
{
    Candidate result;
    bool remembered=prior!=nullptr;
    for(int i=0; i<3; ++i)
    {
        if(progress) progress(i);
        try
        {
            // Always require fresh board evidence including the bull. Try the
            // saved nonlinear model first, then cold-start if it no longer fits.
            Matrix seed=initial(raw[i])*normalize.inv();
            seed*=1/seed(2,2);
            seed(2,2)=1;
            auto& f=result.rig[i];
            bool warm=false;
            if(prior && ids[i]==(*prior)[i].camera)
            {
                try
                {
                    f=solve(raw[i],(*prior)[i].model,true);
                    warm=movement((*prior)[i].model,f.model)<18;
                }
                catch(const std::exception&) { /* retry independently */ }
            }
            if(!warm) f=solve(raw[i],{seed,0},false);
            f.camera=ids[i];
            updatePreview(result,raw,i);
            if(!warm) remembered=false;
            else
            {
                auto similarity=match((*prior)[i].descriptor,f.descriptor);
                if(similarity.shift!=0 || !strong(similarity) || similarity.score<.48) remembered=false;
            }
        }
        catch(const std::exception& e) { throw std::runtime_error("Camera "+std::to_string(i)+" / "+e.what()); }
    }
    if(progress) progress(3);
    if(remembered)
    {
        for(int i=1; i<3; ++i)
            if(compare(result.rig[0].descriptor,result.rig[i].descriptor).shift!=0) remembered=false;
    }
    if(remembered) orient(result,raw,0);
    else if(prior) result.reason="Camera order, board pose or numbers changed. Identify 20 again.";
    return result;
}

bool consistent(const Rig& rig, const Images& raw, const Ids& ids)
{
    try
    {
        for(int i=0; i<3; ++i)
        {
            if(ids[i]!=rig[i].camera || raw[i].size()!=cv::Size(1280,720)) return false;
            cv::Mat coverage;
            auto view=sample(raw[i],rig[i].model.map(256,&coverage));
            auto score=compare(rig[i].descriptor,descriptor(view,coverage));
            if(score.shift!=0 || score.score<.48) return false;
            auto points=measure(sample(raw[i],rig[i].model.map()));
            std::vector<double> offsets;
            for(auto& p : points) offsets.push_back(std::abs(p.offset));
            if(points.size()<160 || median(offsets)>2.5) return false;
        }
        return true;
    }
    catch(const std::exception&) { return false; }
}
}

#include "../vision_source.hpp"
#include "net/dart_protocol.hpp"
#include <cassert>
#include <iostream>

class TestCamera : public CameraVisionSource
{
public:
    Status init() override { return STATUS_OK; }
    void shutdown() override {}
    using CameraVisionSource::m_detections;
};

int main()
{
    // Legacy frame with no preview and no JPEGs. An optional trailing
    // sequence asks for pickup only until the server completes this visit.
    std::vector<uint8_t> packet(4+8+1+4);
    DartFrames frame;
    assert(dartParseFrames(packet,frame) && !frame.collectAfter);
    packet.insert(packet.end(),{0,0,0,0});
    assert(dartParseFrames(packet,frame) && frame.collectAfter==0u);
    packet[17]=42;
    assert(dartParseFrames(packet,frame) && frame.collectAfter==42u && frame.collectAfter!=43u);
    packet.pop_back();
    assert(!dartParseFrames(packet,frame));
    packet.resize(17);
    assert(dartParseFrames(packet,frame) && !frame.collectAfter);

    TestCamera camera;
    std::vector<int> positions;
    int pickups = 0;
    camera.setCallbacks({}, [&](float angle, float) { positions.push_back(static_cast<int>(angle)); },
                       [&] { ++pickups; });
    // Even when inference outpaces the UI, the outgoing player gets the
    // final throw, then one collection, then the incoming player's throw.
    camera.m_detections.publish({{30, 0.5f}}, true);
    camera.m_detections.publish({}, false);
    camera.m_detections.publish({{90, 0.3f}}, false);
    camera.tick(0);
    assert(positions == std::vector<int>{30} && pickups == 0);
    camera.tick(0);
    assert(positions.size() == 1 && pickups == 1);
    camera.tick(0);
    assert(positions.size() == 2 && positions.back() == 90 && pickups == 1);
    for(int i=0; i<120; ++i) camera.tick(0);
    assert(pickups == 1);
    camera.m_detections.publish({}, true);  // Gesture with no confirmed dart.
    camera.tick(0);
    assert(pickups == 2);
    camera.m_detections.publish({}, true);
    camera.resetDarts();
    camera.m_detections.publish({{180,0.4f}}, true); // Old game still finishing.
    camera.tick(0);
    assert(pickups == 2 && positions.size()==2);
    assert(camera.m_detections.consumeReset());
    assert(!camera.m_detections.consumeReset());
    camera.m_detections.publish({{270,0.1f}},false);
    camera.tick(0);
    assert(pickups == 2 && positions.size()==3 && positions.back()==270);
    camera.setCollectionOnly(true);
    assert(camera.m_detections.collectionOnly());
    camera.m_detections.publish({{60,.2f}},false); // In flight during final scoring.
    camera.m_detections.publish({},true);
    camera.setCollectionOnly(true); // Old visit still visible on the game thread.
    assert(!camera.m_detections.collectionOnly());
    camera.m_detections.publish({{75,.7f}},false);
    camera.tick(0);
    assert(pickups==3 && positions.size()==3);
    camera.tick(0);
    assert(positions.size()==4 && positions.back()==75);
    camera.setCollectionOnly(true);
    camera.resetDarts();
    assert(!camera.m_detections.collectionOnly());
    std::cout << "PASS vision/detection_queue\n";
}

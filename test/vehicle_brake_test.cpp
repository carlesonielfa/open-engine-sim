#include "vehicle.h"
#include "vehicle_drag_constraint.h"

#include <gtest/gtest.h>

#include <cmath>

namespace {

// Minimal vehicle: just the virtual rotating mass plus the drag/brake
// constraint, set up the same way Transmission::changeGear sets it up.
struct BrakeRig {
    atg_scs::OptimizedNsvRigidBodySystem system;
    atg_scs::RigidBody mass;
    Vehicle vehicle;
    VehicleDragConstraint drag;

    BrakeRig(double gearRatio, double speed) {
        // Same solver the simulator uses by default; only the Gauss-Seidel
        // path honours the constraint force limits that carry the brake.
        system.initialize(new atg_scs::GaussSeidelSleSolver);

        Vehicle::Parameters params{};
        params.mass = 1000.0;
        params.dragCoefficient = 0.32;
        params.crossSectionArea = 2.0;
        params.diffRatio = 3.5;
        params.tireRadius = 0.3;
        params.rollingResistance = 180.0;
        vehicle.initialize(params);

        const double f = params.tireRadius / (params.diffRatio * gearRatio);
        mass.reset();
        mass.m = params.mass;
        mass.I = params.mass * f * f;
        // Forward travel is negative rotation, as for the engine crankshaft.
        mass.v_theta = -speed / f;
        system.addRigidBody(&mass);

        vehicle.addToSystem(&system, &mass);
        drag.initialize(&mass, &vehicle);
        system.addConstraint(&drag);
    }

    void run(double seconds) {
        const double dt = 1.0 / 200.0;
        for (int i = 0; i < static_cast<int>(seconds / dt); ++i) {
            system.process(dt, 1);
        }
    }
};

}

TEST(VehicleBrake, InputIsClampedAndRejectsInvalidValues) {
    Vehicle vehicle;
    Vehicle::Parameters params{};
    params.mass = 1000.0;
    vehicle.initialize(params);

    vehicle.setBrakeInput(2.0);
    EXPECT_DOUBLE_EQ(vehicle.getBrakeInput(), 1.0);
    vehicle.setBrakeInput(-1.0);
    EXPECT_DOUBLE_EQ(vehicle.getBrakeInput(), 0.0);
    vehicle.setBrakeInput(std::nan(""));
    EXPECT_DOUBLE_EQ(vehicle.getBrakeInput(), 0.0);
    EXPECT_DOUBLE_EQ(vehicle.getBrakeForce(), 0.0);
}

TEST(VehicleBrake, DeceleratesTheVehicleInEveryGear) {
    // Brake force acts at the tires, so the road-speed deceleration must not
    // depend on which gear the driveline is in.
    for (double gearRatio : { 3.6, 2.0, 1.0, 0.8 }) {
        BrakeRig rig(gearRatio, 20.0);
        rig.vehicle.setBrakeInput(0.5);
        rig.run(1.0);

        const double speed = rig.vehicle.getSpeed();
        EXPECT_TRUE(std::isfinite(speed));
        EXPECT_LT(speed, 20.0 - 0.8 * 9.80665 * 0.5);
        EXPECT_GT(speed, 20.0 - 1.2 * 9.80665 * 0.5);
    }
}

TEST(VehicleBrake, StrongerPedalStopsFaster) {
    BrakeRig light(2.0, 20.0);
    light.vehicle.setBrakeInput(0.2);
    light.run(1.0);

    BrakeRig hard(2.0, 20.0);
    hard.vehicle.setBrakeInput(1.0);
    hard.run(1.0);

    EXPECT_LT(hard.vehicle.getSpeed(), light.vehicle.getSpeed());
}

TEST(VehicleBrake, StopsWithoutReversingAndStaysStopped) {
    BrakeRig rig(2.0, 5.0);
    rig.vehicle.setBrakeInput(1.0);
    rig.run(3.0);

    EXPECT_TRUE(std::isfinite(rig.mass.v_theta));
    EXPECT_LE(rig.mass.v_theta, 1e-6);
    EXPECT_LT(rig.vehicle.getSpeed(), 0.05);
}

TEST(VehicleBrake, ReleasedBrakeKeepsOriginalCoastingBehavior) {
    BrakeRig rig(2.0, 20.0);
    rig.vehicle.setBrakeInput(0.0);
    rig.run(1.0);

    // Rolling resistance and aero drag alone remove well under 1 m/s here.
    EXPECT_GT(rig.vehicle.getSpeed(), 19.0);
}

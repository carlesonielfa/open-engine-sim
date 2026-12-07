#include "brake_pedal.h"
#include "crankshaft.h"
#include "engine.h"
#include "transmission.h"
#include "vehicle.h"
#include "vehicle_drag_constraint.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace {

constexpr double kGravity = 9.80665;

// Drives the crankshaft with a constant torque and a little viscous friction.
// Forward rotation is negative in this simulator, as for the real engine.
class TestEngineTorque : public atg_scs::ForceGenerator {
    public:
        atg_scs::RigidBody *crank = nullptr;
        double torque = 0.0;
        double friction = 0.02;

        void apply(atg_scs::SystemState *state) override {
            const int i = crank->index;
            state->t[i] += -torque - friction * state->v_theta[i];
        }
};

// A complete driveline built from the real Engine, Transmission, Vehicle and
// VehicleDragConstraint classes, stepped in the order Simulator uses.
class Driveline {
    public:
        static constexpr double VehicleMass = 1000.0;
        static constexpr double DiffRatio = 3.5;
        static constexpr double TireRadius = 0.3;
        static constexpr int GearCount = 5;

        Driveline() {
            system.initialize(new atg_scs::GaussSeidelSleSolver);

            Engine::Parameters engineParams{};
            engineParams.cylinderBanks = 0;
            engineParams.cylinderCount = 0;
            engineParams.crankshaftCount = 1;
            engineParams.exhaustSystemCount = 0;
            engineParams.intakeCount = 0;
            engineParams.throttle = nullptr;
            engine.initialize(engineParams);

            Crankshaft::Parameters crankParams{};
            crankParams.mass = 10.0;
            crankParams.flywheelMass = 0.0;
            crankParams.momentOfInertia = 0.25;
            crankParams.crankThrow = 0.04;
            crankParams.rodJournals = 0;
            crank = engine.getCrankshaft(0);
            crank->initialize(crankParams);
            crank->m_body.reset();
            crank->m_body.m = crankParams.mass;
            crank->m_body.I = crankParams.momentOfInertia;
            system.addRigidBody(&crank->m_body);

            Vehicle::Parameters vehicleParams{};
            vehicleParams.mass = VehicleMass;
            vehicleParams.dragCoefficient = 0.32;
            vehicleParams.crossSectionArea = 2.0;
            vehicleParams.diffRatio = DiffRatio;
            vehicleParams.tireRadius = TireRadius;
            vehicleParams.rollingResistance = 180.0;
            vehicle.initialize(vehicleParams);

            Transmission::Parameters transmissionParams{};
            transmissionParams.GearCount = GearCount;
            transmissionParams.GearRatios = gearRatios;
            transmissionParams.MaxClutchTorque = 680.0;
            transmission.initialize(transmissionParams);

            // Same initial state as PistonEngineSimulator::loadSimulation.
            mass.reset();
            mass.m = 1.0;
            mass.I = 1.0;
            system.addRigidBody(&mass);

            transmission.addToSystem(&system, &mass, &vehicle, &engine);
            vehicle.addToSystem(&system, &mass);
            drag.initialize(&mass, &vehicle);
            system.addConstraint(&drag);

            torqueSource.crank = &crank->m_body;
            system.addForceGenerator(&torqueSource);

            transmission.setClutchPressure(1.0);
        }

        ~Driveline() { engine.destroy(); }

        // Puts the car in |gear| at |speed| m/s with the clutch locked.
        void launch(int gear, double speed) {
            transmission.changeGear(gear);
            const double omega = -speed / wheelToDriveshaft(gear);
            mass.v_theta = omega;
            crank->m_body.v_theta = omega;
            vehicle.resetTravelledDistance();
        }

        double wheelToDriveshaft(int gear) const {
            return TireRadius / (DiffRatio * gearRatios[gear]);
        }

        void step(double dt) {
            vehicle.update(dt);
            transmission.update(dt);
            system.process(dt, 1);
        }

        void run(double seconds, double dt = 1.0 / 1000.0) {
            const int steps = static_cast<int>(std::lround(seconds / dt));
            for (int i = 0; i < steps; ++i) step(dt);
        }

        double roadSpeed() const { return vehicle.getSpeed(); }
        double engineSpeed() const { return -crank->m_body.v_theta; }
        double vehicleShaftSpeed() const { return -mass.v_theta; }
        bool finite() const {
            return std::isfinite(mass.v_theta) && std::isfinite(crank->m_body.v_theta)
                && std::isfinite(vehicle.getSpeed());
        }

        double gearRatios[GearCount] = { 3.6, 2.2, 1.5, 1.0, 0.8 };

        atg_scs::OptimizedNsvRigidBodySystem system;
        Engine engine;
        Crankshaft *crank = nullptr;
        Vehicle vehicle;
        Transmission transmission;
        atg_scs::RigidBody mass;
        VehicleDragConstraint drag;
        TestEngineTorque torqueSource;
};

}

TEST(BrakeDriveline, EngagedBrakingSlowsRoadAndEngineTogether) {
    Driveline braked;
    braked.launch(2, 20.0);
    braked.vehicle.setBrakeInput(0.5);
    braked.run(1.0);

    Driveline coasting;
    coasting.launch(2, 20.0);
    coasting.run(1.0);

    const double dropIdeal = 0.5 * kGravity * 1.0;
    const double drop = 20.0 - braked.roadSpeed();
    EXPECT_TRUE(braked.finite());
    EXPECT_GT(drop, 0.8 * dropIdeal);
    EXPECT_LT(drop, 1.3 * dropIdeal);

    // The engine follows the real driveline: it is locked to the wheels and
    // therefore falls with them, instead of being forced down separately.
    EXPECT_NEAR(braked.engineSpeed() / braked.vehicleShaftSpeed(), 1.0, 0.01);
    EXPECT_LT(braked.engineSpeed(), 0.9 * coasting.engineSpeed());
}

TEST(BrakeDriveline, NeutralBrakingSlowsRoadButNotEngine) {
    auto build = [](Driveline &d, double brake) {
        d.launch(2, 20.0);
        d.transmission.changeGear(-1);
        d.crank->m_body.v_theta = -300.0;
        d.vehicle.setBrakeInput(brake);
        d.run(1.0);
    };

    Driveline braked;
    build(braked, 0.5);
    Driveline coasting;
    build(coasting, 0.0);

    EXPECT_TRUE(braked.finite());
    EXPECT_LT(braked.roadSpeed(), coasting.roadSpeed() - 3.0);
    // With the clutch open the brake has no path to the engine.
    EXPECT_NEAR(braked.engineSpeed(), coasting.engineSpeed(), 1e-6);
}

TEST(BrakeDriveline, BrakingFromStandstillInNeutralDoesNothing) {
    Driveline d;
    d.vehicle.setBrakeInput(1.0);
    d.run(1.0);

    EXPECT_TRUE(d.finite());
    EXPECT_LT(d.roadSpeed(), 1e-6);
    EXPECT_LE(d.mass.v_theta, 1e-9);
}

TEST(BrakeDriveline, DownshiftWhileBrakingStaysStableAndEngineBrakes) {
    Driveline d;
    d.launch(3, 25.0);
    d.vehicle.setBrakeInput(0.6);

    double previous = d.roadSpeed();
    auto runChecked = [&](double seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 1000); ++i) {
            d.step(1.0 / 1000.0);
            ASSERT_TRUE(d.finite());
            ASSERT_LE(d.roadSpeed(), previous + 1e-6);
            ASSERT_LE(d.mass.v_theta, 1e-9);
            previous = d.roadSpeed();
        }
    };

    runChecked(0.4);
    d.transmission.changeGear(2);
    const double engineBeforeShift = d.engineSpeed();
    runChecked(0.4);
    d.transmission.changeGear(1);
    runChecked(0.4);

    // The lower gear drags the engine up to the new wheel-driven speed, which
    // is real engine braking, and the two ends end up locked again.
    EXPECT_GT(d.engineSpeed(), 0.0);
    EXPECT_NEAR(d.engineSpeed() / d.vehicleShaftSpeed(), 1.0, 0.03);
    EXPECT_GT(engineBeforeShift, 0.0);
}

TEST(BrakeDriveline, ThrottleAndBrakeCompetePhysically) {
    auto speedAfter = [](double throttleTorque, double brake) {
        Driveline d;
        d.torqueSource.torque = throttleTorque;
        d.launch(1, 15.0);
        d.vehicle.setBrakeInput(brake);
        d.run(1.0);
        EXPECT_TRUE(d.finite());
        return d.roadSpeed();
    };

    // Light brake against strong engine torque: the car still accelerates.
    EXPECT_GT(speedAfter(200.0, 0.1), 15.0);
    // Full brake overpowers that engine torque: the car slows.
    EXPECT_LT(speedAfter(200.0, 1.0), 15.0);
    // Throttle fights the brake, so it slows less than without throttle.
    EXPECT_GT(speedAfter(200.0, 1.0), speedAfter(0.0, 1.0));
}

TEST(BrakeDriveline, GradualReleaseFadesTheBrakeSmoothly) {
    Driveline d;
    d.launch(2, 30.0);
    BrakePedal pedal;

    // 120 Hz frames, 1 kHz physics.
    constexpr double frame = 1.0 / 120.0;
    std::vector<double> speedAtTenthSecond;
    double nextSample = 0.0;
    for (double t = 0.0; t < 2.0; t += frame) {
        pedal.update(t < 1.0, frame);
        d.vehicle.setBrakeInput(pedal.value());
        if (t >= nextSample) {
            speedAtTenthSecond.push_back(d.roadSpeed());
            nextSample += 0.1;
        }
        d.run(frame, 1.0 / 1000.0);
        ASSERT_TRUE(d.finite());
    }

    // Deceleration over each 0.1 s window, from the moment of release on,
    // must never grow, and it must end near plain coasting.
    double previousDecel = 1e9;
    for (size_t i = 11; i + 1 < speedAtTenthSecond.size(); ++i) {
        const double decel = (speedAtTenthSecond[i] - speedAtTenthSecond[i + 1]) / 0.1;
        EXPECT_LE(decel, previousDecel + 0.05);
        previousDecel = decel;
    }
    EXPECT_LT(previousDecel, 0.6);
}

TEST(BrakeDriveline, BrakesConsistentlyAcrossSpeeds) {
    struct Case { int gear; double speed; };
    for (const Case &c : { Case{ 1, 5.0 }, Case{ 2, 15.0 }, Case{ 3, 30.0 } }) {
        Driveline d;
        d.launch(c.gear, c.speed);
        d.vehicle.setBrakeInput(1.0);
        d.run(0.25);

        const double decel = (c.speed - d.roadSpeed()) / 0.25;
        EXPECT_GT(decel, 0.7 * kGravity) << "speed " << c.speed;
        EXPECT_LT(decel, 1.3 * kGravity) << "speed " << c.speed;
    }

    Driveline d;
    d.launch(2, 15.0);
    d.vehicle.setBrakeInput(1.0);
    for (int i = 0; i < 5000 && d.roadSpeed() > 0.05; ++i) d.step(1.0 / 1000.0);
    const double idealDistance = 15.0 * 15.0 / (2.0 * kGravity);
    EXPECT_GT(d.vehicle.getTravelledDistance(), 0.7 * idealDistance);
    EXPECT_LT(d.vehicle.getTravelledDistance(), 1.4 * idealDistance);
}

TEST(BrakeDriveline, SolverStaysStableUnderRapidPedalChanges) {
    Driveline d;
    d.torqueSource.torque = 100.0;
    d.launch(1, 10.0);

    for (int i = 0; i < 4000; ++i) {
        d.vehicle.setBrakeInput((i / 20) % 2 == 0 ? 1.0 : 0.0);
        d.step(1.0 / 1000.0);
        ASSERT_TRUE(d.finite()) << "step " << i;
        ASSERT_LE(d.mass.v_theta, 1e-9) << "step " << i;
        ASSERT_LT(d.roadSpeed(), 60.0) << "step " << i;
    }
}

TEST(BrakeDriveline, ResultDoesNotDependOnUpdateRate) {
    auto speedAfterOneSecond = [](double dt) {
        Driveline d;
        d.launch(2, 20.0);
        d.vehicle.setBrakeInput(0.5);
        d.run(1.0, dt);
        EXPECT_TRUE(d.finite());
        return d.roadSpeed();
    };

    const double reference = speedAfterOneSecond(1.0 / 10000.0);
    const double referenceDrop = 20.0 - reference;
    for (double dt : { 1.0 / 60.0, 1.0 / 240.0, 1.0 / 1000.0 }) {
        EXPECT_NEAR(20.0 - speedAfterOneSecond(dt), referenceDrop, 0.03 * referenceDrop)
            << "dt " << dt;
    }
}

TEST(BrakePedal, RampDoesNotDependOnFrameRate) {
    for (double fps : { 30.0, 60.0, 144.0, 240.0 }) {
        const double dt = 1.0 / fps;
        // Whole frames cannot hit an arbitrary time exactly, so the position
        // may differ from the ideal linear ramp by at most one frame's step.
        const double applyQuantum = BrakePedal::ApplyRate * dt + 1e-9;
        const double releaseQuantum = BrakePedal::ReleaseRate * dt + 1e-9;

        BrakePedal pedal;
        int frames = static_cast<int>(std::lround(0.4 * fps));
        for (int i = 0; i < frames; ++i) pedal.update(true, dt);
        const double applied = pedal.value();
        EXPECT_NEAR(applied, BrakePedal::ApplyRate * 0.4, applyQuantum) << "fps " << fps;
        EXPECT_NEAR(applied, BrakePedal::ApplyRate * frames * dt, 1e-9) << "fps " << fps;

        frames = static_cast<int>(std::lround(0.1 * fps));
        for (int i = 0; i < frames; ++i) pedal.update(false, dt);
        EXPECT_NEAR(pedal.value(), applied - BrakePedal::ReleaseRate * frames * dt, 1e-9)
            << "fps " << fps;
        EXPECT_NEAR(pedal.value(), BrakePedal::ApplyRate * 0.4 - BrakePedal::ReleaseRate * 0.1,
            applyQuantum + releaseQuantum) << "fps " << fps;

        for (int i = 0; i < static_cast<int>(2.0 * fps); ++i) pedal.update(false, dt);
        EXPECT_DOUBLE_EQ(pedal.value(), 0.0);

        for (int i = 0; i < static_cast<int>(2.0 * fps); ++i) pedal.update(true, dt);
        EXPECT_DOUBLE_EQ(pedal.value(), 1.0);
    }
}

TEST(BrakePedal, IgnoresInvalidTimeStepsAndResets) {
    BrakePedal pedal;
    pedal.update(true, 0.0);
    pedal.update(true, -1.0);
    pedal.update(true, std::nan(""));
    EXPECT_DOUBLE_EQ(pedal.value(), 0.0);

    pedal.update(true, 10.0);
    EXPECT_DOUBLE_EQ(pedal.value(), 1.0);
    pedal.reset();
    EXPECT_DOUBLE_EQ(pedal.value(), 0.0);
}

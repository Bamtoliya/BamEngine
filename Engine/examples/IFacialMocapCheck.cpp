#include "IFacialMocapReceiver.h"
#include "AvatarTrackingTypes.h"

#include <cmath>
#include <iostream>
#include <string_view>

namespace
{
	using namespace Engine;
	using namespace Engine::Avatar;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[IFacialMocapCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[IFacialMocapCheck] PASS: " << description << '\n';
		return true;
	}
}

int main()
{
	bool allOk = true;

	IFacialMocapConfig cfg{};
	cfg.normalizeArkitSideSuffix = true;
	IFacialMocapReceiver receiver;

	// 1. ARKit 52 표정 + Head/Eye 혼합 패킷 파싱 검증.
	{
		const std::string_view samplePacket =
			"eyeBlink_L-100|eyeBlink_R-25|jawOpen-60|mouthSmile_L-80|"
			"=head#15.0,-20.0,5.0,0.01,0.02,-0.50|"
			"rightEye#2.0,-5.0,0.0|leftEye#2.0,-5.0,0.0";

		const bool ok = receiver.ProcessDatagram(samplePacket, 1.0);
		allOk &= Expect(ok, "IFacialMocapReceiver parses combined blendshape + head + eye packet");

		const auto& frame = receiver.GetLatestFrame();
		allOk &= Expect(frame.valid && frame.sequence == 1u, "Parsed frame marked valid with sequence 1");
		allOk &= Expect(frame.blendshapes.contains("eyeBlinkLeft") && std::abs(frame.blendshapes.at("eyeBlinkLeft") - 1.0f) < 1e-4f,
			"eyeBlink_L-100 normalizes to eyeBlinkLeft=1.0");
		allOk &= Expect(frame.blendshapes.contains("eyeBlinkRight") && std::abs(frame.blendshapes.at("eyeBlinkRight") - 0.25f) < 1e-4f,
			"eyeBlink_R-25 normalizes to eyeBlinkRight=0.25");
		allOk &= Expect(frame.blendshapes.contains("jawOpen") && std::abs(frame.blendshapes.at("jawOpen") - 0.60f) < 1e-4f,
			"jawOpen-60 normalizes to jawOpen=0.60");
		allOk &= Expect(frame.bonePoses.contains("Head") && frame.bonePoses.at("Head").hasRotation && frame.bonePoses.at("Head").hasPosition,
			"Head bone rotation and position decoded");
		allOk &= Expect(frame.bonePoses.contains("LeftEye") && frame.bonePoses.contains("RightEye"),
			"LeftEye and RightEye gaze rotations decoded");
	}

	// 2. 잘못된/빈 패킷 안전 거부 검증.
	{
		allOk &= Expect(!receiver.ProcessDatagram("", 2.0), "Empty datagram rejected safely");
		allOk &= Expect(!receiver.ProcessDatagram("invalid_payload_without_delimiters", 2.1), "Malformed datagram rejected safely");
		allOk &= Expect(receiver.GetMalformedPackets() == 2u, "Malformed packet counter incremented accurately");
	}

	// 3. AvatarTrackingApplier 통합 인제스트 검증.
	{
		AvatarTrackingApplier applier;
		const bool ingested = applier.IngestFrame(receiver.GetLatestFrame(), 2.2);
		applier.Update(1.0f / 60.0f, 2.2);
		allOk &= Expect(ingested && applier.IsTrackingActive(), "AvatarTrackingApplier ingests iFacialMocap frame cleanly");
	}

	return allOk ? 0 : 1;
}

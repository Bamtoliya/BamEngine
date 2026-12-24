// Jolt.h는 모든 Jolt 헤더보다 먼저 인클루드해야 한다.
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/SoftBody/SoftBodyContactListener.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>

#include "JoltPhysicsWorld.h"
#include "JoltJobSystemBridge.h"
#include "CharacterControllerComponent.h"
#include "ColliderComponent.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "JointComponent.h"
#include "PhysicsMaterial.h"
#include "RigidBodyComponent.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace Engine
{
	namespace
	{
		namespace ObjectLayers
		{
			static constexpr JPH::ObjectLayer NON_MOVING = 0;
			static constexpr JPH::ObjectLayer MOVING = 1;
			static constexpr JPH::ObjectLayer SENSOR = 2;
			static constexpr JPH::ObjectLayer NUM_LAYERS = 3;
		}

		namespace BroadPhaseLayers
		{
			static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
			static constexpr JPH::BroadPhaseLayer MOVING(1);
			static constexpr JPH::uint NUM_LAYERS = 2;
		}

		inline JPH::Vec3 ToJoltVec3(const vec3& v)
		{
			return JPH::Vec3(v.x, v.y, v.z);
		}

		inline JPH::RVec3 ToJoltRVec3(const vec3& v)
		{
			return JPH::RVec3(v.x, v.y, v.z);
		}

		inline vec3 FromJoltVec3(JPH::Vec3Arg v)
		{
			return vec3(v.GetX(), v.GetY(), v.GetZ());
		}

		inline vec3 FromJoltRVec3(JPH::RVec3Arg v)
		{
			return vec3(static_cast<f32>(v.GetX()), static_cast<f32>(v.GetY()), static_cast<f32>(v.GetZ()));
		}

		inline JPH::Quat ToJoltQuat(const quat& q)
		{
			const f32 len2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
			if (!std::isfinite(len2) || len2 <= 1.0e-8f)
				return JPH::Quat::sIdentity();
			const quat n = glm::normalize(q);
			return JPH::Quat(n.x, n.y, n.z, n.w);
		}

		inline quat FromJoltQuat(JPH::QuatArg q)
		{
			return quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ());
		}

		inline uint64 EncodeEntityUserData(entt::entity entity)
		{
			return static_cast<uint64>(static_cast<uint32>(entity));
		}

		inline entt::entity DecodeEntityUserData(uint64 userData)
		{
			return static_cast<entt::entity>(static_cast<uint32>(userData));
		}

		inline uint64 MakeOrderedPairKey(uint32 a, uint32 b)
		{
			if (b < a)
				std::swap(a, b);
			return (static_cast<uint64>(a) << 32u) | static_cast<uint64>(b);
		}

		inline bool IsFiniteVec3(const vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		inline bool IsFiniteQuat(const quat& q)
		{
			return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
		}

		inline bool IsEntityPhysicsActive(const entt::registry& world, entt::entity entity)
		{
			const auto* flag = world.try_get<FlagComponent>(entity);
			return !flag || (flag->IsActive() && !HasFlag(flag->flags, EEntityFlag::Paused) && !HasFlag(flag->flags, EEntityFlag::Dead));
		}

		inline void DecomposeWorldMatrix(const mat4& worldMatrix, vec3& outPos, quat& outRot, vec3& outScale)
		{
			outPos = vec3(worldMatrix[3]);
			const glm::dvec3 c0(worldMatrix[0]);
			const glm::dvec3 c1(worldMatrix[1]);
			const glm::dvec3 c2(worldMatrix[2]);
			glm::dvec3 dScale(glm::length(c0), glm::length(c1), glm::length(c2));
			glm::dmat3 rotMat(1.0);
			if (dScale.x > 1.0e-6) rotMat[0] = c0 / dScale.x;
			if (dScale.y > 1.0e-6) rotMat[1] = c1 / dScale.y;
			if (dScale.z > 1.0e-6) rotMat[2] = c2 / dScale.z;
			if (glm::determinant(rotMat) < 0.0)
			{
				dScale.x = -dScale.x;
				rotMat[0] = -rotMat[0];
			}
			outScale = vec3(static_cast<f32>(dScale.x), static_cast<f32>(dScale.y), static_cast<f32>(dScale.z));
			const glm::dquat dRot = glm::normalize(glm::quat_cast(rotMat));
			outRot = glm::normalize(quat(
				static_cast<f32>(dRot.w),
				static_cast<f32>(dRot.x),
				static_cast<f32>(dRot.y),
				static_cast<f32>(dRot.z)));
			if (!IsFiniteQuat(outRot))
				outRot = quat(1.0f, 0.0f, 0.0f, 0.0f);
		}

		inline f32 ResolveFriction(const ColliderComponent& col)
		{
			if (const auto* mat = col.GetMaterial().Get(); mat && mat->HasValidParameters())
				return std::max(0.0f, mat->DynamicFriction);
			return std::max(0.0f, col.GetSettings().Friction);
		}

		inline f32 ResolveRestitution(const ColliderComponent& col)
		{
			if (const auto* mat = col.GetMaterial().Get(); mat && mat->HasValidParameters())
				return std::clamp(mat->Restitution, 0.0f, 1.0f);
			return std::clamp(col.GetSettings().Restitution, 0.0f, 1.0f);
		}

		inline uint64 HashCombine(uint64 seed, uint64 value)
		{
			seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
			return seed;
		}

		inline uint64 HashFloat(f32 v)
		{
			uint32 bits = 0u;
			std::memcpy(&bits, &v, sizeof(bits));
			return bits;
		}

		inline uint64 ComputeShapeSignature(const ColliderComponent& col)
		{
			uint64 h = 1469598103934665603ULL;
			h = HashCombine(h, static_cast<uint64>(col.GetShapeType()));
			h = HashCombine(h, HashFloat(col.GetOffset().x));
			h = HashCombine(h, HashFloat(col.GetOffset().y));
			h = HashCombine(h, HashFloat(col.GetOffset().z));
			if (const auto* box = std::get_if<BoxShape>(&col.GetShape()))
			{
				h = HashCombine(h, HashFloat(box->Size.x));
				h = HashCombine(h, HashFloat(box->Size.y));
				h = HashCombine(h, HashFloat(box->Size.z));
			}
			else if (const auto* sph = std::get_if<SphereShape>(&col.GetShape()))
			{
				h = HashCombine(h, HashFloat(sph->Radius));
			}
			else if (const auto* cap = std::get_if<CapsuleShape>(&col.GetShape()))
			{
				h = HashCombine(h, HashFloat(cap->Radius));
				h = HashCombine(h, HashFloat(cap->Height));
			}
			return h;
		}

		JPH::ShapeRefC CreateJoltShapeFromCollider(const ColliderComponent& col, const vec3& scale)
		{
			const vec3 absScale = glm::abs(scale);
			if (!IsFiniteVec3(absScale) || absScale.x <= 1.0e-5f || absScale.y <= 1.0e-5f || absScale.z <= 1.0e-5f)
				return nullptr;

			JPH::ShapeRefC innerShape;
			if (const auto* box = std::get_if<BoxShape>(&col.GetShape()))
			{
				if (!box->HasValidParameters())
					return nullptr;
				const vec3 halfExtents = glm::max(box->Size * 0.5f * absScale, vec3(0.005f));
				const f32 minHalf = std::min(halfExtents.x, std::min(halfExtents.y, halfExtents.z));
				const f32 convexRadius = std::min(0.01f, minHalf * 0.1f);
				JPH::BoxShapeSettings settings(ToJoltVec3(halfExtents), convexRadius);
				auto result = settings.Create();
				if (result.HasError())
					return nullptr;
				innerShape = result.Get();
			}
			else if (const auto* sph = std::get_if<SphereShape>(&col.GetShape()))
			{
				if (!sph->HasValidParameters())
					return nullptr;
				const f32 maxScale = std::max(absScale.x, std::max(absScale.y, absScale.z));
				const f32 radius = std::max(0.005f, sph->Radius * maxScale);
				JPH::SphereShapeSettings settings(radius);
				auto result = settings.Create();
				if (result.HasError())
					return nullptr;
				innerShape = result.Get();
			}
			else if (const auto* cap = std::get_if<CapsuleShape>(&col.GetShape()))
			{
				if (!cap->HasValidParameters())
					return nullptr;
				const f32 scaleXZ = std::max(absScale.x, absScale.z);
				const f32 radius = std::max(0.005f, cap->Radius * scaleXZ);
				const f32 halfCyl = std::max(0.0f, (cap->Height * 0.5f - cap->Radius) * absScale.y);
				if (halfCyl <= 1.0e-4f)
				{
					JPH::SphereShapeSettings settings(radius);
					auto result = settings.Create();
					if (result.HasError())
						return nullptr;
					innerShape = result.Get();
				}
				else
				{
					JPH::CapsuleShapeSettings settings(halfCyl, radius);
					auto result = settings.Create();
					if (result.HasError())
						return nullptr;
					innerShape = result.Get();
				}
			}
			else
			{
				// MeshShape는 PhysicsDomainHooks::RenderHooks::RaycastMeshHandle 또는 RegisterMeshBody로 처리
				return nullptr;
			}

			const vec3 offset = col.GetOffset() * scale;
			if (IsFiniteVec3(offset) && glm::dot(offset, offset) > 1.0e-10f)
			{
				JPH::RotatedTranslatedShapeSettings rtSettings(ToJoltVec3(offset), JPH::Quat::sIdentity(), innerShape);
				auto result = rtSettings.Create();
				if (result.HasError())
					return innerShape;
				return result.Get();
			}
			return innerShape;
		}

		void JoltTraceCallback(const char* inFMT, ...)
		{
			va_list args;
			va_start(args, inFMT);
			char buffer[1024];
			std::vsnprintf(buffer, sizeof(buffer), inFMT, args);
			va_end(args);
			std::cerr << "[Jolt] " << buffer << '\n';
		}

#ifdef JPH_ENABLE_ASSERTS
		bool JoltAssertFailedCallback(const char* inExpression, const char* inMessage, const char* inFile, JPH::uint inLine)
		{
			std::cerr << "[Jolt Assert] " << inFile << ":" << inLine << ": (" << inExpression << ") "
				<< (inMessage ? inMessage : "") << '\n';
			return false;
		}
#endif

		struct JoltGlobalRuntime
		{
			std::unique_ptr<JoltJobSystemBridge> JobSystem;

			JoltGlobalRuntime()
			{
				JPH::RegisterDefaultAllocator();
				JPH::Trace = JoltTraceCallback;
				JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = JoltAssertFailedCallback;)
				if (!JPH::Factory::sInstance)
					JPH::Factory::sInstance = new JPH::Factory();
				JPH::RegisterTypes();
				if (!JPH::VerifyJoltVersionID())
					std::cerr << "[Jolt] ABI version mismatch detected!\n";
				JobSystem = std::make_unique<JoltJobSystemBridge>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers);
			}
		};

		JoltGlobalRuntime& EnsureJoltRuntime()
		{
			static JoltGlobalRuntime runtime;
			return runtime;
		}

		class BamBroadPhaseLayerInterface final : public JPH::BroadPhaseLayerInterface
		{
		public:
			BamBroadPhaseLayerInterface()
			{
				m_ObjectToBroadPhase[ObjectLayers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
				m_ObjectToBroadPhase[ObjectLayers::MOVING] = BroadPhaseLayers::MOVING;
				m_ObjectToBroadPhase[ObjectLayers::SENSOR] = BroadPhaseLayers::MOVING;
			}

			JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }

			JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
			{
				if (inLayer >= ObjectLayers::NUM_LAYERS)
					return BroadPhaseLayers::MOVING;
				return m_ObjectToBroadPhase[inLayer];
			}

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
			const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
			{
				switch (static_cast<JPH::BroadPhaseLayer::Type>(inLayer))
				{
				case 0: return "NON_MOVING";
				case 1: return "MOVING";
				default: return "UNKNOWN";
				}
			}
#endif

		private:
			JPH::BroadPhaseLayer m_ObjectToBroadPhase[ObjectLayers::NUM_LAYERS];
		};

		class BamObjectVsBroadPhaseLayerFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
			{
				switch (inLayer1)
				{
				case ObjectLayers::NON_MOVING:
					return inLayer2 == BroadPhaseLayers::MOVING;
				case ObjectLayers::MOVING:
				case ObjectLayers::SENSOR:
					return true;
				default:
					return false;
				}
			}
		};

		class BamObjectLayerPairFilter final : public JPH::ObjectLayerPairFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override
			{
				if (inObject1 == ObjectLayers::NON_MOVING && inObject2 == ObjectLayers::NON_MOVING)
					return false;
				return true;
			}
		};

		class BamLayerGroupFilter final : public JPH::GroupFilter
		{
		public:
			bool CanCollide(const JPH::CollisionGroup& inGroup1, const JPH::CollisionGroup& inGroup2) const override
			{
				const uint32 layer1 = static_cast<uint32>(inGroup1.GetGroupID());
				const uint32 mask1 = static_cast<uint32>(inGroup1.GetSubGroupID());
				const uint32 layer2 = static_cast<uint32>(inGroup2.GetGroupID());
				const uint32 mask2 = static_cast<uint32>(inGroup2.GetSubGroupID());
				return ((layer1 & mask2) != 0u) && ((layer2 & mask1) != 0u);
			}
		};

		class BamQueryBodyFilter final : public JPH::BodyFilter
		{
		public:
			BamQueryBodyFilter(uint32 layerMask, bool includeTrigger, entt::entity ignoreEntity)
				: m_LayerMask(layerMask), m_IncludeTrigger(includeTrigger), m_IgnoreEntity(ignoreEntity)
			{
			}

			bool ShouldCollideLocked(const JPH::Body& inBody) const override
			{
				if (inBody.IsSoftBody())
					return false;
				const entt::entity entity = DecodeEntityUserData(inBody.GetUserData());
				if (entity == m_IgnoreEntity)
					return false;
				if (!m_IncludeTrigger && inBody.IsSensor())
					return false;
				const uint32 bodyLayer = static_cast<uint32>(inBody.GetCollisionGroup().GetGroupID());
				if ((bodyLayer & m_LayerMask) == 0u)
					return false;
				return true;
			}

		private:
			uint32 m_LayerMask;
			bool m_IncludeTrigger;
			entt::entity m_IgnoreEntity;
		};

		class BamContactListener final : public JPH::ContactListener
		{
		public:
			const std::unordered_set<uint64>* DisabledCollisionPairs = nullptr;
			std::mutex ContactsMutex;
			std::vector<CollisionEvent> FrameSolidContacts;
			std::unordered_set<uint64> ActiveSensorPairs;

			void BeginStep()
			{
				std::lock_guard<std::mutex> lock(ContactsMutex);
				FrameSolidContacts.clear();
				ActiveSensorPairs.clear();
			}

			JPH::ValidateResult OnContactValidate(
				const JPH::Body& inBody1,
				const JPH::Body& inBody2,
				JPH::RVec3Arg,
				const JPH::CollideShapeResult&) override
			{
				if (DisabledCollisionPairs && !DisabledCollisionPairs->empty())
				{
					const uint64 pairKey = MakeOrderedPairKey(
						static_cast<uint32>(inBody1.GetUserData()),
						static_cast<uint32>(inBody2.GetUserData()));
					if (DisabledCollisionPairs->contains(pairKey))
						return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
				}
				return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
			}

			void RecordContact(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold)
			{
				const entt::entity e1 = DecodeEntityUserData(inBody1.GetUserData());
				const entt::entity e2 = DecodeEntityUserData(inBody2.GetUserData());
				if (e1 == entt::null || e2 == entt::null || e1 == e2)
					return;

				if (inBody1.IsSensor() || inBody2.IsSensor())
				{
					const uint64 key = MakeOrderedPairKey(static_cast<uint32>(e1), static_cast<uint32>(e2));
					std::lock_guard<std::mutex> lock(ContactsMutex);
					ActiveSensorPairs.insert(key);
					return;
				}

				CollisionEvent ev{};
				ev.entityA = e1;
				ev.entityB = e2;
				ev.contactPoint = inManifold.mRelativeContactPointsOn1.empty()
					? FromJoltRVec3(inManifold.mBaseOffset)
					: FromJoltRVec3(inManifold.GetWorldSpaceContactPointOn1(0));
				// Jolt mWorldSpaceNormal은 Body 2를 밀어내는 방향이므로 Body 1 기준 법선은 부호 반전한다.
				ev.contactNormal = -FromJoltVec3(inManifold.mWorldSpaceNormal);
				ev.penetrationDepth = std::max(0.0f, inManifold.mPenetrationDepth);
				const vec3 v1 = inBody1.IsStatic() ? vec3(0.0f) : FromJoltVec3(inBody1.GetLinearVelocity());
				const vec3 v2 = inBody2.IsStatic() ? vec3(0.0f) : FromJoltVec3(inBody2.GetLinearVelocity());
				ev.relativeVelocity = v1 - v2;
				ev.type = ECollisionEventType::Enter;

				if (ev.entityB < ev.entityA)
				{
					std::swap(ev.entityA, ev.entityB);
					ev.contactNormal = -ev.contactNormal;
					ev.relativeVelocity = -ev.relativeVelocity;
				}

				std::lock_guard<std::mutex> lock(ContactsMutex);
				FrameSolidContacts.push_back(ev);
			}

			void OnContactAdded(
				const JPH::Body& inBody1,
				const JPH::Body& inBody2,
				const JPH::ContactManifold& inManifold,
				JPH::ContactSettings&) override
			{
				RecordContact(inBody1, inBody2, inManifold);
			}

			void OnContactPersisted(
				const JPH::Body& inBody1,
				const JPH::Body& inBody2,
				const JPH::ContactManifold& inManifold,
				JPH::ContactSettings&) override
			{
				RecordContact(inBody1, inBody2, inManifold);
			}
		};

		class BamBodyActivationListener final : public JPH::BodyActivationListener
		{
		public:
			void OnBodyActivated(const JPH::BodyID&, JPH::uint64) override {}
			void OnBodyDeactivated(const JPH::BodyID&, JPH::uint64) override {}
		};

		class BamSoftBodyContactListener final : public JPH::SoftBodyContactListener
		{
		public:
			JPH::SoftBodyValidateResult OnSoftBodyContactValidate(
				const JPH::Body& inSoftBody,
				const JPH::Body& inOtherBody,
				JPH::SoftBodyContactSettings&) override
			{
				if (inOtherBody.IsSensor())
					return JPH::SoftBodyValidateResult::RejectContact;
				// mUserData에 코어 강체 엔티티 ID가 저장돼 있으면 자기 코어 강체와만 충돌을 제외한다.
				const uint64 ignored = inSoftBody.GetUserData();
				if (ignored != 0ull && ignored == inOtherBody.GetUserData())
					return JPH::SoftBodyValidateResult::RejectContact;
				return JPH::SoftBodyValidateResult::AcceptContact;
			}
		};

		struct SoftBodyRecord
		{
			JPH::BodyID BodyId;
			std::vector<vec3> RestPositions;
			uint32 SurfaceVertexCount = 0u;
		};

		struct BodyRecord
		{
			JPH::BodyID BodyId;
			ERigidBodyType BodyType = ERigidBodyType::Static;
			uint64 ShapeSignature = 0u;
			vec3 ShapeScale = vec3(1.0f);
			uint32 CollisionLayer = 1u;
			uint32 CollisionMask = 0xFFFFFFFFu;
			bool IsSensor = false;
			bool UseCCD = false;
			bool FreezeRotation = false;
			bool IsCustomBody = false; // HeightField / ConvexHull / Mesh 직접 등록 바디
			bool IsHeightField = false;
			f32 Mass = 1.0f;
			f32 Friction = 0.5f;
			f32 Restitution = 0.0f;
			f32 LinearDamping = 0.0f;
			f32 AngularDamping = 0.0f;
			f32 GravityScale = 1.0f;
			vec3 LastSyncedPos = vec3(0.0f);
			quat LastSyncedRot = quat(1.0f, 0.0f, 0.0f, 0.0f);
			vec3 LastSyncedLinVel = vec3(0.0f);
			vec3 LastSyncedAngVel = vec3(0.0f);
			uint64 SeenFrame = 0u;
		};

		struct JointRecord
		{
			JPH::Ref<JPH::TwoBodyConstraint> Constraint;
			entt::entity EntityA = entt::null;
			entt::entity EntityB = entt::null;
			vec3 AnchorA = vec3(0.0f);
			vec3 AnchorB = vec3(0.0f);
			f32 RestLength = 1.0f;
			bool EnableCollision = false;
			uint64 SeenFrame = 0u;
		};

		struct CustomConstraintRecord
		{
			EJoltConstraintType Type = EJoltConstraintType::Distance;
			uint32 KeyA = 0u;
			uint32 KeyB = 0u;
			vec3 LocalAxisA = vec3(0.0f, 1.0f, 0.0f);
			JPH::Ref<JPH::TwoBodyConstraint> Constraint;
		};

		inline vec3 OrthogonalizeNormal(const vec3& axis, const vec3& preferredNormal)
		{
			vec3 ortho = preferredNormal - axis * glm::dot(preferredNormal, axis);
			if (glm::length(ortho) > 1.0e-4f)
				return glm::normalize(ortho);
			const vec3 fallback = (std::abs(axis.x) < 0.8f) ? vec3(1.0f, 0.0f, 0.0f) : vec3(0.0f, 1.0f, 0.0f);
			return glm::normalize(glm::cross(axis, fallback));
		}

		inline JPH::EMotorState ToJoltMotorState(EPhysicsMotorMode mode)
		{
			switch (mode)
			{
			case EPhysicsMotorMode::Velocity: return JPH::EMotorState::Velocity;
			case EPhysicsMotorMode::Position: return JPH::EMotorState::Position;
			case EPhysicsMotorMode::PositionAndVelocity: return JPH::EMotorState::PositionAndVelocity;
			default: return JPH::EMotorState::Off;
			}
		}

		inline JPH::MotorSettings ToJoltMotorSettings(const PhysicsJointMotorSettings& settings)
		{
			const f32 freq = std::isfinite(settings.frequency) ? std::max(0.0f, settings.frequency) : 0.0f;
			const f32 damp = std::isfinite(settings.damping) ? std::max(0.0f, settings.damping) : 0.0f;
			const f32 maxTorque = std::isfinite(settings.maxTorque) ? std::max(0.0f, settings.maxTorque) : 0.0f;
			const f32 maxForce = std::isfinite(settings.maxForce) ? std::max(0.0f, settings.maxForce) : 0.0f;
			JPH::MotorSettings ms(JPH::ESpringMode::FrequencyAndDamping, freq, damp);
			ms.SetTorqueLimit(maxTorque);
			ms.SetForceLimit(maxForce);
			return ms;
		}

		struct CharacterRecord
		{
			JPH::Ref<JPH::CharacterVirtual> Character;
			f32 Height = 2.0f;
			f32 Radius = 0.5f;
			vec3 Center = vec3(0.0f, 1.0f, 0.0f);
			f32 SlopeLimitDegrees = 45.0f;
		};

		struct JoltRuntimeInitGuard
		{
			JoltRuntimeInitGuard() { EnsureJoltRuntime(); }
		};

		constexpr f32 kMaxQueryDistance = 1.0e5f;
	}

	struct JoltPhysicsWorld::Impl
	{
		static constexpr JPH::uint cMaxBodies = 65536u;
		static constexpr JPH::uint cNumBodyMutexes = 0u;
		static constexpr JPH::uint cMaxBodyPairs = 65536u;
		static constexpr JPH::uint cMaxContactConstraints = 32768u;
		static constexpr JPH::uint cTempAllocatorBytes = 16u * 1024u * 1024u;

		// Must be the very first member so JPH::RegisterDefaultAllocator() runs before TempAllocator / GroupFilter / PhysicsSystem!
		JoltRuntimeInitGuard RuntimeGuard;
		JPH::TempAllocatorImplWithMallocFallback TempAllocator;
		BamBroadPhaseLayerInterface BroadPhaseLayerInterface;
		BamObjectVsBroadPhaseLayerFilter ObjectVsBroadPhaseFilter;
		BamObjectLayerPairFilter ObjectLayerPairFilter;
		JPH::Ref<BamLayerGroupFilter> GroupFilter;
		BamContactListener ContactListener;
		BamBodyActivationListener ActivationListener;
		BamSoftBodyContactListener SoftBodyContactListener;
		JPH::PhysicsSystem System;

		std::unordered_map<uint32, BodyRecord> Bodies;
		std::unordered_map<uint32, JointRecord> EcsJoints;
		std::unordered_map<uint64, CustomConstraintRecord> CustomConstraints;
		std::unordered_map<uint64, std::pair<uint32, uint32>> CustomConstraintNoCollidePairs;
		std::unordered_set<uint64> DisabledCollisionPairs;
		std::unordered_map<uint32, CharacterRecord> Characters;
		std::unordered_map<uint64, SoftBodyRecord> SoftBodies;

		uint64 SyncFrame = 0u;
		uint64 NextCustomConstraintHandle = 1u;
		uint64 NextSoftBodyHandle = 1u;
		uint32 PendingBroadphaseAdds = 0u;
		bool BroadPhaseOptimized = false;
		uint32 HeightFieldCount = 0u;

		Impl()
			: TempAllocator(cTempAllocatorBytes)
			, GroupFilter(new BamLayerGroupFilter())
		{
			EnsureJoltRuntime();
			System.Init(
				cMaxBodies,
				cNumBodyMutexes,
				cMaxBodyPairs,
				cMaxContactConstraints,
				BroadPhaseLayerInterface,
				ObjectVsBroadPhaseFilter,
				ObjectLayerPairFilter);
			ContactListener.DisabledCollisionPairs = &DisabledCollisionPairs;
			System.SetContactListener(&ContactListener);
			System.SetBodyActivationListener(&ActivationListener);
			System.SetSoftBodyContactListener(&SoftBodyContactListener);
		}

		~Impl()
		{
			Characters.clear();
			{
				auto& bodyInterface = System.GetBodyInterfaceNoLock();
				for (auto& [handle, sb] : SoftBodies)
				{
					if (!sb.BodyId.IsInvalid())
					{
						if (bodyInterface.IsAdded(sb.BodyId))
							bodyInterface.RemoveBody(sb.BodyId);
						bodyInterface.DestroyBody(sb.BodyId);
					}
				}
				SoftBodies.clear();
			}
			for (auto& [handle, rec] : CustomConstraints)
			{
				if (rec.Constraint)
					System.RemoveConstraint(rec.Constraint);
			}
			CustomConstraints.clear();

			for (auto& [entityId, joint] : EcsJoints)
			{
				if (joint.Constraint)
					System.RemoveConstraint(joint.Constraint);
			}
			EcsJoints.clear();

			auto& bodyInterface = System.GetBodyInterfaceNoLock();
			for (auto& [entityId, rec] : Bodies)
			{
				if (!rec.BodyId.IsInvalid())
				{
					if (bodyInterface.IsAdded(rec.BodyId))
						bodyInterface.RemoveBody(rec.BodyId);
					bodyInterface.DestroyBody(rec.BodyId);
				}
			}
			Bodies.clear();
		}

		void RemoveCustomConstraintsForBody(uint32 key)
		{
			bool pairsChanged = false;
			for (auto it = CustomConstraints.begin(); it != CustomConstraints.end(); )
			{
				if (it->second.KeyA == key || it->second.KeyB == key)
				{
					if (it->second.Constraint)
						System.RemoveConstraint(it->second.Constraint);
					if (CustomConstraintNoCollidePairs.erase(it->first) > 0u)
						pairsChanged = true;
					it = CustomConstraints.erase(it);
				}
				else
				{
					++it;
				}
			}
			if (pairsChanged)
				RebuildDisabledCollisionPairs();
		}

		void RemoveBodyByKey(uint32 key)
		{
			auto it = Bodies.find(key);
			if (it == Bodies.end())
				return;

			RemoveCustomConstraintsForBody(key);

			auto& bodyInterface = System.GetBodyInterfaceNoLock();
			if (!it->second.BodyId.IsInvalid())
			{
				if (bodyInterface.IsAdded(it->second.BodyId))
					bodyInterface.RemoveBody(it->second.BodyId);
				bodyInterface.DestroyBody(it->second.BodyId);
			}
			if (it->second.IsHeightField && HeightFieldCount > 0u)
				--HeightFieldCount;
			Bodies.erase(it);
		}

		void RebuildDisabledCollisionPairs()
		{
			DisabledCollisionPairs.clear();
			for (const auto& [entityId, joint] : EcsJoints)
			{
				if (!joint.EnableCollision && joint.EntityA != entt::null && joint.EntityB != entt::null)
					DisabledCollisionPairs.insert(MakeOrderedPairKey(static_cast<uint32>(joint.EntityA), static_cast<uint32>(joint.EntityB)));
			}
			for (const auto& [handle, pair] : CustomConstraintNoCollidePairs)
			{
				DisabledCollisionPairs.insert(MakeOrderedPairKey(pair.first, pair.second));
			}
		}

		bool CreateOrRecreateEcsBody(
			entt::entity entity,
			const ColliderComponent& col,
			const RigidBodyComponent* rb,
			const vec3& worldPos,
			const quat& worldRot,
			const vec3& worldScale)
		{
			const uint32 key = static_cast<uint32>(entity);
			RemoveBodyByKey(key);

			JPH::ShapeRefC shape = CreateJoltShapeFromCollider(col, worldScale);
			if (!shape)
				return false;

			const auto& settings = col.GetSettings();
			const ERigidBodyType bodyType = rb ? rb->BodyType : ERigidBodyType::Static;
			const bool isSensor = settings.IsTrigger;

			JPH::EMotionType motionType = JPH::EMotionType::Static;
			JPH::ObjectLayer objectLayer = ObjectLayers::NON_MOVING;
			if (bodyType == ERigidBodyType::Dynamic)
			{
				motionType = JPH::EMotionType::Dynamic;
				objectLayer = isSensor ? ObjectLayers::SENSOR : ObjectLayers::MOVING;
			}
			else if (bodyType == ERigidBodyType::Kinematic)
			{
				motionType = JPH::EMotionType::Kinematic;
				objectLayer = isSensor ? ObjectLayers::SENSOR : ObjectLayers::MOVING;
			}
			else
			{
				motionType = JPH::EMotionType::Static;
				objectLayer = isSensor ? ObjectLayers::SENSOR : ObjectLayers::NON_MOVING;
			}

			JPH::BodyCreationSettings bcs(shape, ToJoltRVec3(worldPos), ToJoltQuat(worldRot), motionType, objectLayer);
			bcs.mUserData = EncodeEntityUserData(entity);
			bcs.mIsSensor = isSensor;
			bcs.mCollisionGroup = JPH::CollisionGroup(GroupFilter, settings.CollisionLayer, settings.CollisionMask);
			bcs.mFriction = ResolveFriction(col);
			bcs.mRestitution = ResolveRestitution(col);

			if (bodyType == ERigidBodyType::Dynamic && rb)
			{
				const f32 safeMass = (std::isfinite(rb->Mass) && rb->Mass > 0.0f) ? rb->Mass : 1.0f;
				bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
				bcs.mMassPropertiesOverride.mMass = safeMass;
				bcs.mLinearDamping = (std::isfinite(rb->LinearDamping) && rb->LinearDamping >= 0.0f) ? rb->LinearDamping : 0.0f;
				bcs.mAngularDamping = (std::isfinite(rb->AngularDamping) && rb->AngularDamping >= 0.0f) ? rb->AngularDamping : 0.0f;
				bcs.mGravityFactor = std::isfinite(rb->GravityScale) ? rb->GravityScale : 1.0f;
				bcs.mMotionQuality = rb->UseCCD ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
				bcs.mAllowedDOFs = rb->FreezeRotation
					? (JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ)
					: JPH::EAllowedDOFs::All;
				bcs.mLinearVelocity = IsFiniteVec3(rb->LinearVelocity) ? ToJoltVec3(rb->LinearVelocity) : JPH::Vec3::sZero();
				bcs.mAngularVelocity = (!rb->FreezeRotation && IsFiniteVec3(rb->AngularVelocity)) ? ToJoltVec3(rb->AngularVelocity) : JPH::Vec3::sZero();
				bcs.mAllowSleeping = true;
			}
			else if (bodyType == ERigidBodyType::Kinematic && rb)
			{
				bcs.mCollideKinematicVsNonDynamic = isSensor;
				bcs.mLinearVelocity = IsFiniteVec3(rb->LinearVelocity) ? ToJoltVec3(rb->LinearVelocity) : JPH::Vec3::sZero();
			}

			auto& bodyInterface = System.GetBodyInterface();
			const JPH::EActivation activation = (bodyType == ERigidBodyType::Static || (rb && rb->IsSleeping))
				? JPH::EActivation::DontActivate
				: JPH::EActivation::Activate;
			const JPH::BodyID bodyId = bodyInterface.CreateAndAddBody(bcs, activation);
			if (bodyId.IsInvalid())
				return false;

			BodyRecord rec{};
			rec.BodyId = bodyId;
			rec.BodyType = bodyType;
			rec.ShapeSignature = ComputeShapeSignature(col);
			rec.ShapeScale = glm::abs(worldScale);
			rec.CollisionLayer = settings.CollisionLayer;
			rec.CollisionMask = settings.CollisionMask;
			rec.IsSensor = isSensor;
			rec.UseCCD = rb ? rb->UseCCD : false;
			rec.FreezeRotation = rb ? rb->FreezeRotation : false;
			rec.Mass = (rb && std::isfinite(rb->Mass) && rb->Mass > 0.0f) ? rb->Mass : 1.0f;
			rec.Friction = bcs.mFriction;
			rec.Restitution = bcs.mRestitution;
			rec.LinearDamping = bcs.mLinearDamping;
			rec.AngularDamping = bcs.mAngularDamping;
			rec.GravityScale = bcs.mGravityFactor;
			rec.LastSyncedPos = worldPos;
			rec.LastSyncedRot = worldRot;
			rec.LastSyncedLinVel = rb && IsFiniteVec3(rb->LinearVelocity) ? rb->LinearVelocity : vec3(0.0f);
			rec.LastSyncedAngVel = rb && IsFiniteVec3(rb->AngularVelocity) ? rb->AngularVelocity : vec3(0.0f);
			rec.SeenFrame = SyncFrame;
			Bodies[key] = rec;
			++PendingBroadphaseAdds;
			return true;
		}

		void SyncEcsJoints(entt::registry& world)
		{
			auto jointView = world.view<JointComponent>();
			bool disabledPairsDirty = false;
			for (auto entity : jointView)
			{
				if (!IsComponentEnabled<JointComponent>(world, entity) || !IsEntityPhysicsActive(world, entity))
					continue;
				const auto& joint = jointView.get<JointComponent>(entity);
				if (!joint.Enabled || joint.ConnectedEntity == entt::null || joint.ConnectedEntity == entity || !world.valid(joint.ConnectedEntity))
					continue;
				if (!std::isfinite(joint.RestLength) || joint.RestLength < 0.0f)
					continue;

				const uint32 keyA = static_cast<uint32>(entity);
				const uint32 keyB = static_cast<uint32>(joint.ConnectedEntity);
				auto itA = Bodies.find(keyA);
				auto itB = Bodies.find(keyB);
				if (itA == Bodies.end() || itB == Bodies.end())
					continue;
				if (itA->second.BodyType != ERigidBodyType::Dynamic && itB->second.BodyType != ERigidBodyType::Dynamic)
					continue;

				auto jIt = EcsJoints.find(keyA);
				const bool needsCreate = (jIt == EcsJoints.end()) ||
					jIt->second.EntityB != joint.ConnectedEntity ||
					glm::length(jIt->second.AnchorA - joint.LocalAnchor) > 1.0e-4f ||
					glm::length(jIt->second.AnchorB - joint.ConnectedLocalAnchor) > 1.0e-4f ||
					std::abs(jIt->second.RestLength - joint.RestLength) > 1.0e-4f ||
					jIt->second.EnableCollision != joint.EnableCollision;

				if (needsCreate)
				{
					if (jIt != EcsJoints.end() && jIt->second.Constraint)
						System.RemoveConstraint(jIt->second.Constraint);

					JPH::DistanceConstraintSettings dcs;
					dcs.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					dcs.mPoint1 = ToJoltRVec3(joint.LocalAnchor);
					dcs.mPoint2 = ToJoltRVec3(joint.ConnectedLocalAnchor);
					dcs.mMinDistance = joint.RestLength;
					dcs.mMaxDistance = joint.RestLength;

					JPH::TwoBodyConstraint* created = System.GetBodyInterface().CreateConstraint(&dcs, itA->second.BodyId, itB->second.BodyId);
					if (created)
					{
						System.AddConstraint(created);
						JointRecord rec{};
						rec.Constraint = created;
						rec.EntityA = entity;
						rec.EntityB = joint.ConnectedEntity;
						rec.AnchorA = joint.LocalAnchor;
						rec.AnchorB = joint.ConnectedLocalAnchor;
						rec.RestLength = joint.RestLength;
						rec.EnableCollision = joint.EnableCollision;
						rec.SeenFrame = SyncFrame;
						EcsJoints[keyA] = std::move(rec);
						disabledPairsDirty = true;
					}
				}
				else
				{
					jIt->second.SeenFrame = SyncFrame;
				}
			}

			for (auto it = EcsJoints.begin(); it != EcsJoints.end(); )
			{
				if (it->second.SeenFrame != SyncFrame)
				{
					if (it->second.Constraint)
						System.RemoveConstraint(it->second.Constraint);
					it = EcsJoints.erase(it);
					disabledPairsDirty = true;
				}
				else
				{
					++it;
				}
			}

			if (disabledPairsDirty)
				RebuildDisabledCollisionPairs();
		}

		template <typename ShapePtr>
		bool CastShapeClosest(
			const ShapePtr& shape,
			const vec3& startPos,
			const quat& startRot,
			const vec3& direction,
			SceneSweepHit& outHit,
			const SweepQuery& query) const
		{
			outHit = {};
			if (!shape || query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance))
				return false;
			const f32 dirLenSq = glm::dot(direction, direction);
			if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-8f)
				return false;

			const vec3 dir = direction / std::sqrt(dirLenSq);
			const f32 effectiveDist = std::min(query.maxDistance, kMaxQueryDistance);

			const JPH::RMat44 startTransform = JPH::RMat44::sRotationTranslation(ToJoltQuat(startRot), ToJoltRVec3(startPos));
			const JPH::RShapeCast shapeCast = JPH::RShapeCast::sFromWorldTransform(
				shape, JPH::Vec3::sReplicate(1.0f), startTransform, ToJoltVec3(dir * effectiveDist));

			JPH::ShapeCastSettings castSettings;
			castSettings.mReturnDeepestPoint = true;
			castSettings.mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces;
			castSettings.mBackFaceModeConvex = JPH::EBackFaceMode::IgnoreBackFaces;

			JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
			BamQueryBodyFilter bodyFilter(query.layerMask, query.includeTrigger, query.ignoreEntity);
			const JPH::RVec3 baseOffset = ToJoltRVec3(startPos);

			System.GetNarrowPhaseQuery().CastShape(
				shapeCast, castSettings, baseOffset, collector, {}, {}, bodyFilter);

			if (!collector.HadHit())
				return false;

			const auto& res = collector.mHit;
			const entt::entity hitEntity = DecodeEntityUserData(System.GetBodyInterface().GetUserData(res.mBodyID2));
			outHit.Entity = hitEntity;
			outHit.Hit.hasHit = true;
			outHit.Hit.distance = res.mFraction * effectiveDist;
			outHit.Hit.point = FromJoltRVec3(baseOffset + res.mContactPointOn2);
			const JPH::Vec3 penAxis = res.mPenetrationAxis;
			const f32 penLen = penAxis.Length();
			outHit.Hit.normal = (penLen > 1.0e-6f) ? FromJoltVec3(-penAxis / penLen) : -dir;
			return true;
		}

		template <typename ShapePtr>
		void CastShapeAll(
			const ShapePtr& shape,
			const vec3& startPos,
			const quat& startRot,
			const vec3& direction,
			const SweepQuery& query,
			std::vector<SceneSweepHit>& outHits) const
		{
			if (!shape || query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance))
				return;
			const f32 dirLenSq = glm::dot(direction, direction);
			if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-8f)
				return;

			const vec3 dir = direction / std::sqrt(dirLenSq);
			const f32 effectiveDist = std::min(query.maxDistance, kMaxQueryDistance);

			const JPH::RMat44 startTransform = JPH::RMat44::sRotationTranslation(ToJoltQuat(startRot), ToJoltRVec3(startPos));
			const JPH::RShapeCast shapeCast = JPH::RShapeCast::sFromWorldTransform(
				shape, JPH::Vec3::sReplicate(1.0f), startTransform, ToJoltVec3(dir * effectiveDist));

			JPH::ShapeCastSettings castSettings;
			castSettings.mReturnDeepestPoint = true;
			castSettings.mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces;
			castSettings.mBackFaceModeConvex = JPH::EBackFaceMode::IgnoreBackFaces;

			JPH::ClosestHitPerBodyCollisionCollector<JPH::CastShapeCollector> collector;
			BamQueryBodyFilter bodyFilter(query.layerMask, query.includeTrigger, query.ignoreEntity);
			const JPH::RVec3 baseOffset = ToJoltRVec3(startPos);

			System.GetNarrowPhaseQuery().CastShape(
				shapeCast, castSettings, baseOffset, collector, {}, {}, bodyFilter);

			collector.Sort();
			const auto& bodyInterface = System.GetBodyInterface();
			for (const auto& res : collector.mHits)
			{
				SceneSweepHit hit{};
				hit.Entity = DecodeEntityUserData(bodyInterface.GetUserData(res.mBodyID2));
				hit.Hit.hasHit = true;
				hit.Hit.distance = res.mFraction * effectiveDist;
				hit.Hit.point = FromJoltRVec3(baseOffset + res.mContactPointOn2);
				const JPH::Vec3 penAxis = res.mPenetrationAxis;
				const f32 penLen = penAxis.Length();
				hit.Hit.normal = (penLen > 1.0e-6f) ? FromJoltVec3(-penAxis / penLen) : -dir;
				outHits.push_back(hit);
			}
		}

		template <typename ShapePtr>
		void CollideShapeAll(
			const ShapePtr& shape,
			const vec3& centerPos,
			const quat& rot,
			const OverlapQuery& query,
			std::vector<SceneOverlapHit>& outHits) const
		{
			if (!shape)
				return;

			const JPH::RMat44 comTransform = JPH::RMat44::sRotationTranslation(ToJoltQuat(rot), ToJoltRVec3(centerPos));
			JPH::CollideShapeSettings collideSettings;
			collideSettings.mBackFaceMode = JPH::EBackFaceMode::IgnoreBackFaces;

			JPH::ClosestHitPerBodyCollisionCollector<JPH::CollideShapeCollector> collector;
			BamQueryBodyFilter bodyFilter(query.layerMask, query.includeTrigger, query.ignoreEntity);
			const JPH::RVec3 baseOffset = ToJoltRVec3(centerPos);

			System.GetNarrowPhaseQuery().CollideShape(
				shape, JPH::Vec3::sReplicate(1.0f), comTransform, collideSettings, baseOffset, collector, {}, {}, bodyFilter);

			const auto& bodyInterface = System.GetBodyInterface();
			for (const auto& res : collector.mHits)
			{
				SceneOverlapHit hit{};
				hit.Entity = DecodeEntityUserData(bodyInterface.GetUserData(res.mBodyID2));
				hit.Hit.hasHit = true;
				hit.Hit.point = FromJoltRVec3(baseOffset + res.mContactPointOn2);
				const JPH::Vec3 penAxis = res.mPenetrationAxis;
				const f32 penLen = penAxis.Length();
				hit.Hit.normal = (penLen > 1.0e-6f) ? FromJoltVec3(-penAxis / penLen) : vec3(0.0f, 1.0f, 0.0f);
				hit.Hit.denetrationDepth = std::max(0.0f, res.mPenetrationDepth);
				outHits.push_back(hit);
			}
		}
	};

	JoltPhysicsWorld::JoltPhysicsWorld() : m_Impl(std::make_unique<Impl>()) {}
	JoltPhysicsWorld::~JoltPhysicsWorld() = default;
	JoltPhysicsWorld::JoltPhysicsWorld(JoltPhysicsWorld&&) noexcept = default;
	JoltPhysicsWorld& JoltPhysicsWorld::operator=(JoltPhysicsWorld&&) noexcept = default;

	void JoltPhysicsWorld::SyncFromRegistry(entt::registry& world, const PhysicsSettings& settings, f32 dt)
	{
		++m_Impl->SyncFrame;
		auto& bodyInterface = m_Impl->System.GetBodyInterface();

		// 1. 물리 설정 동기화
		m_Impl->System.SetGravity(ToJoltVec3(settings.Gravity3D));
		JPH::PhysicsSettings joltSettings = m_Impl->System.GetPhysicsSettings();
		joltSettings.mNumVelocitySteps = settings.JoltVelocityIterations > 0
			? settings.JoltVelocityIterations : std::max(10, settings.VelocityIterations);
		joltSettings.mNumPositionSteps = settings.JoltPositionIterations > 0 ? settings.JoltPositionIterations : 2;
		m_Impl->System.SetPhysicsSettings(joltSettings);

		// 2. ColliderComponent를 가진 엔티티 동기화
		auto colView = world.view<ColliderComponent, WorldTransformComponent>();
		for (auto entity : colView)
		{
			if (!IsComponentEnabled<ColliderComponent>(world, entity) || !IsEntityPhysicsActive(world, entity))
				continue;

			const auto& col = colView.get<ColliderComponent>(entity);
			const auto& colSettings = col.GetSettings();
			if (!colSettings.Enabled)
				continue;
			// MeshShape는 별도 RegisterMeshBody 또는 RenderHooks 경로를 사용한다.
			if (std::holds_alternative<MeshShape>(col.GetShape()))
				continue;

			const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
			const bool hasParent = hierarchy && hierarchy->parent != entt::null;
			auto* rb = (!hasParent && IsComponentEnabled<RigidBodyComponent>(world, entity))
				? world.try_get<RigidBodyComponent>(entity)
				: nullptr;

			const auto& worldTr = colView.get<WorldTransformComponent>(entity);
			vec3 worldPos(0.0f), worldScale(1.0f);
			quat worldRot(1.0f, 0.0f, 0.0f, 0.0f);
			DecomposeWorldMatrix(worldTr.worldMatrix, worldPos, worldRot, worldScale);
			if (!IsFiniteVec3(worldPos))
				continue;

			const uint32 key = static_cast<uint32>(entity);
			auto it = m_Impl->Bodies.find(key);
			const ERigidBodyType desiredType = rb ? rb->BodyType : ERigidBodyType::Static;
			const uint64 shapeSig = ComputeShapeSignature(col);
			const vec3 absScale = glm::abs(worldScale);
			const bool desiredFreezeRot = rb ? rb->FreezeRotation : false;
			const f32 desiredMass = (rb && std::isfinite(rb->Mass) && rb->Mass > 0.0f) ? rb->Mass : 1.0f;

			const bool needsRecreate = (it == m_Impl->Bodies.end()) ||
				it->second.IsCustomBody ||
				it->second.BodyType != desiredType ||
				it->second.ShapeSignature != shapeSig ||
				glm::length(absScale - it->second.ShapeScale) > 1.0e-3f ||
				it->second.IsSensor != colSettings.IsTrigger ||
				it->second.FreezeRotation != desiredFreezeRot ||
				(desiredType == ERigidBodyType::Dynamic && std::abs(it->second.Mass - desiredMass) > 1.0e-4f);

			if (needsRecreate)
			{
				if (!m_Impl->CreateOrRecreateEcsBody(entity, col, rb, worldPos, worldRot, worldScale))
					continue;
				it = m_Impl->Bodies.find(key);
			}

			auto& rec = it->second;
			rec.SeenFrame = m_Impl->SyncFrame;

			// 레이어 / 마스크 / 재질 / CCD 갱신
			if (rec.CollisionLayer != colSettings.CollisionLayer || rec.CollisionMask != colSettings.CollisionMask)
			{
				rec.CollisionLayer = colSettings.CollisionLayer;
				rec.CollisionMask = colSettings.CollisionMask;
				bodyInterface.SetCollisionGroup(rec.BodyId, JPH::CollisionGroup(m_Impl->GroupFilter, rec.CollisionLayer, rec.CollisionMask));
			}

			const f32 friction = ResolveFriction(col);
			if (std::abs(rec.Friction - friction) > 1.0e-4f)
			{
				rec.Friction = friction;
				bodyInterface.SetFriction(rec.BodyId, friction);
			}
			const f32 restitution = ResolveRestitution(col);
			if (std::abs(rec.Restitution - restitution) > 1.0e-4f)
			{
				rec.Restitution = restitution;
				bodyInterface.SetRestitution(rec.BodyId, restitution);
			}

			if (rb && desiredType == ERigidBodyType::Dynamic)
			{
				if (rec.UseCCD != rb->UseCCD)
				{
					rec.UseCCD = rb->UseCCD;
					bodyInterface.SetMotionQuality(rec.BodyId, rb->UseCCD ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete);
				}
				if (std::isfinite(rb->GravityScale) && std::abs(rec.GravityScale - rb->GravityScale) > 1.0e-4f)
				{
					rec.GravityScale = rb->GravityScale;
					bodyInterface.SetGravityFactor(rec.BodyId, rb->GravityScale);
				}

				const bool posChanged = glm::length(worldPos - rec.LastSyncedPos) > 1.0e-4f;
				const bool rotChanged = std::abs(glm::dot(worldRot, rec.LastSyncedRot)) < 0.99999f;
				if (posChanged || rotChanged)
				{
					bodyInterface.SetPositionAndRotation(rec.BodyId, ToJoltRVec3(worldPos), ToJoltQuat(worldRot), JPH::EActivation::Activate);
					rec.LastSyncedPos = worldPos;
					rec.LastSyncedRot = worldRot;
				}

				if (IsFiniteVec3(rb->LinearVelocity) && glm::length(rb->LinearVelocity - rec.LastSyncedLinVel) > 1.0e-4f)
				{
					bodyInterface.SetLinearVelocity(rec.BodyId, ToJoltVec3(rb->LinearVelocity));
					rec.LastSyncedLinVel = rb->LinearVelocity;
				}
				if (!rb->FreezeRotation && IsFiniteVec3(rb->AngularVelocity) && glm::length(rb->AngularVelocity - rec.LastSyncedAngVel) > 1.0e-4f)
				{
					bodyInterface.SetAngularVelocity(rec.BodyId, ToJoltVec3(rb->AngularVelocity));
					rec.LastSyncedAngVel = rb->AngularVelocity;
				}

				const vec3 force = rb->AccumulatedForce;
				const vec3 torque = rb->AccumulatedTorque;
				rb->AccumulatedForce = vec3(0.0f);
				rb->AccumulatedTorque = vec3(0.0f);
				if (IsFiniteVec3(force) && glm::dot(force, force) > 1.0e-8f)
					bodyInterface.AddForce(rec.BodyId, ToJoltVec3(force), JPH::EActivation::Activate);
				if (!rb->FreezeRotation && IsFiniteVec3(torque) && glm::dot(torque, torque) > 1.0e-8f)
					bodyInterface.AddTorque(rec.BodyId, ToJoltVec3(torque), JPH::EActivation::Activate);

				if (!rb->IsSleeping && !bodyInterface.IsActive(rec.BodyId))
					bodyInterface.ActivateBody(rec.BodyId);
			}
			else if (rb && desiredType == ERigidBodyType::Kinematic)
			{
				rb->AccumulatedForce = vec3(0.0f);
				rb->AccumulatedTorque = vec3(0.0f);
				const vec3 linVel = IsFiniteVec3(rb->LinearVelocity) ? rb->LinearVelocity : vec3(0.0f);
				const vec3 targetPos = worldPos + linVel * dt;
				if (dt > 1.0e-6f)
					bodyInterface.MoveKinematic(rec.BodyId, ToJoltRVec3(targetPos), ToJoltQuat(worldRot), dt);
				else
					bodyInterface.SetPositionAndRotation(rec.BodyId, ToJoltRVec3(worldPos), ToJoltQuat(worldRot), JPH::EActivation::Activate);
				rec.LastSyncedPos = worldPos;
				rec.LastSyncedRot = worldRot;
				rec.LastSyncedLinVel = linVel;
			}
			else
			{
				const bool posChanged = glm::length(worldPos - rec.LastSyncedPos) > 1.0e-4f;
				const bool rotChanged = std::abs(glm::dot(worldRot, rec.LastSyncedRot)) < 0.99999f;
				if (posChanged || rotChanged)
				{
					bodyInterface.SetPositionAndRotation(rec.BodyId, ToJoltRVec3(worldPos), ToJoltQuat(worldRot), JPH::EActivation::DontActivate);
					rec.LastSyncedPos = worldPos;
					rec.LastSyncedRot = worldRot;
				}
			}

			// Dirty 플래그 해제
			if (auto* mutableCol = world.try_get<ColliderComponent>(entity); mutableCol && mutableCol->IsDirty())
				mutableCol->ClearDirty();
		}

		// 3. 삭제되거나 비활성화된 ECS 바디 정리 (직접 등록된 HeightField/ConvexHull/Mesh 제외)
		for (auto it = m_Impl->Bodies.begin(); it != m_Impl->Bodies.end(); )
		{
			if (!it->second.IsCustomBody && it->second.SeenFrame != m_Impl->SyncFrame)
			{
				m_Impl->RemoveCustomConstraintsForBody(it->first);
				if (!it->second.BodyId.IsInvalid())
				{
					if (bodyInterface.IsAdded(it->second.BodyId))
						bodyInterface.RemoveBody(it->second.BodyId);
					bodyInterface.DestroyBody(it->second.BodyId);
				}
				it = m_Impl->Bodies.erase(it);
			}
			else if (it->second.IsCustomBody && !world.valid(static_cast<entt::entity>(it->first)))
			{
				m_Impl->RemoveCustomConstraintsForBody(it->first);
				if (!it->second.BodyId.IsInvalid())
				{
					if (bodyInterface.IsAdded(it->second.BodyId))
						bodyInterface.RemoveBody(it->second.BodyId);
					bodyInterface.DestroyBody(it->second.BodyId);
				}
				if (it->second.IsHeightField && m_Impl->HeightFieldCount > 0u)
					--m_Impl->HeightFieldCount;
				it = m_Impl->Bodies.erase(it);
			}
			else
			{
				++it;
			}
		}

		// 4. JointComponent 동기화
		m_Impl->SyncEcsJoints(world);

		// 5. 대규모 배치 추가 시 BroadPhase 최적화
		if (!m_Impl->BroadPhaseOptimized || m_Impl->PendingBroadphaseAdds >= 32u)
		{
			m_Impl->System.OptimizeBroadPhase();
			m_Impl->BroadPhaseOptimized = true;
			m_Impl->PendingBroadphaseAdds = 0u;
		}
	}

	void JoltPhysicsWorld::SyncCollidersForQuery(const entt::registry& world)
	{
		++m_Impl->SyncFrame;
		auto& bodyInterface = m_Impl->System.GetBodyInterface();

		auto colView = world.view<const ColliderComponent, const WorldTransformComponent>();
		for (auto entity : colView)
		{
			if (!IsComponentEnabled<ColliderComponent>(world, entity) || !IsEntityPhysicsActive(world, entity))
				continue;

			const auto& col = colView.get<const ColliderComponent>(entity);
			const auto& colSettings = col.GetSettings();
			if (!colSettings.Enabled || std::holds_alternative<MeshShape>(col.GetShape()))
				continue;

			const auto& worldTr = colView.get<const WorldTransformComponent>(entity);
			vec3 worldPos(0.0f), worldScale(1.0f);
			quat worldRot(1.0f, 0.0f, 0.0f, 0.0f);
			DecomposeWorldMatrix(worldTr.worldMatrix, worldPos, worldRot, worldScale);
			if (!IsFiniteVec3(worldPos))
				continue;

			const uint32 key = static_cast<uint32>(entity);
			auto it = m_Impl->Bodies.find(key);
			const auto* rb = IsComponentEnabled<RigidBodyComponent>(world, entity)
				? world.try_get<RigidBodyComponent>(entity)
				: nullptr;
			const uint64 shapeSig = ComputeShapeSignature(col);
			const vec3 absScale = glm::abs(worldScale);

			if (it == m_Impl->Bodies.end() ||
				(!it->second.IsCustomBody && (it->second.ShapeSignature != shapeSig ||
					glm::length(absScale - it->second.ShapeScale) > 1.0e-3f ||
					it->second.IsSensor != colSettings.IsTrigger)))
			{
				if (!m_Impl->CreateOrRecreateEcsBody(entity, col, rb, worldPos, worldRot, worldScale))
					continue;
				it = m_Impl->Bodies.find(key);
			}

			auto& rec = it->second;
			rec.SeenFrame = m_Impl->SyncFrame;

			if (rec.CollisionLayer != colSettings.CollisionLayer || rec.CollisionMask != colSettings.CollisionMask)
			{
				rec.CollisionLayer = colSettings.CollisionLayer;
				rec.CollisionMask = colSettings.CollisionMask;
				bodyInterface.SetCollisionGroup(rec.BodyId, JPH::CollisionGroup(m_Impl->GroupFilter, rec.CollisionLayer, rec.CollisionMask));
			}

			const bool posChanged = glm::length(worldPos - rec.LastSyncedPos) > 1.0e-4f;
			const bool rotChanged = std::abs(glm::dot(worldRot, rec.LastSyncedRot)) < 0.99999f;
			if (posChanged || rotChanged)
			{
				bodyInterface.SetPositionAndRotation(rec.BodyId, ToJoltRVec3(worldPos), ToJoltQuat(worldRot), JPH::EActivation::DontActivate);
				rec.LastSyncedPos = worldPos;
				rec.LastSyncedRot = worldRot;
			}
		}

		for (auto it = m_Impl->Bodies.begin(); it != m_Impl->Bodies.end(); )
		{
			if (!it->second.IsCustomBody && it->second.SeenFrame != m_Impl->SyncFrame)
			{
				m_Impl->RemoveCustomConstraintsForBody(it->first);
				if (!it->second.BodyId.IsInvalid())
				{
					if (bodyInterface.IsAdded(it->second.BodyId))
						bodyInterface.RemoveBody(it->second.BodyId);
					bodyInterface.DestroyBody(it->second.BodyId);
				}
				it = m_Impl->Bodies.erase(it);
			}
			else
			{
				++it;
			}
		}

		if (m_Impl->PendingBroadphaseAdds > 0u || !m_Impl->BroadPhaseOptimized)
		{
			m_Impl->System.OptimizeBroadPhase();
			m_Impl->BroadPhaseOptimized = true;
			m_Impl->PendingBroadphaseAdds = 0u;
		}
	}

	void JoltPhysicsWorld::Step(entt::registry& world, const PhysicsSettings& settings, f32 dt)
	{
		if (!std::isfinite(dt) || dt <= 0.0f)
			return;

		SyncFromRegistry(world, settings, dt);

		m_Impl->ContactListener.BeginStep();
		auto& runtime = EnsureJoltRuntime();
		const int collisionSteps = settings.JoltCollisionSteps > 0 ? settings.JoltCollisionSteps
			: std::clamp(static_cast<int>(std::ceil(dt * 60.0f)), 1, 4);
		m_Impl->System.Update(dt, collisionSteps, &m_Impl->TempAllocator, runtime.JobSystem.get());

		// Jolt 시뮬레이션 결과를 ECS Transform/RigidBody로 역동기화
		auto& bodyInterface = m_Impl->System.GetBodyInterface();
		for (auto& [key, rec] : m_Impl->Bodies)
		{
			if (rec.BodyType == ERigidBodyType::Static)
				continue;

			const entt::entity entity = static_cast<entt::entity>(key);
			if (!world.valid(entity))
				continue;

			auto* tr = world.try_get<TransformComponent>(entity);
			auto* worldTr = world.try_get<WorldTransformComponent>(entity);
			auto* rb = world.try_get<RigidBodyComponent>(entity);
			if (!tr || !worldTr || !rb)
				continue;

			JPH::RVec3 jPos;
			JPH::Quat jRot;
			bodyInterface.GetPositionAndRotation(rec.BodyId, jPos, jRot);
			const vec3 newPos = FromJoltRVec3(jPos);
			const quat newRot = FromJoltQuat(jRot);
			const vec3 newLinVel = FromJoltVec3(bodyInterface.GetLinearVelocity(rec.BodyId));
			const vec3 newAngVel = FromJoltVec3(bodyInterface.GetAngularVelocity(rec.BodyId));
			const bool isActive = bodyInterface.IsActive(rec.BodyId);

			if (!IsFiniteVec3(newPos) || !IsFiniteQuat(newRot) || !IsFiniteVec3(newLinVel) || !IsFiniteVec3(newAngVel))
				continue;

			auto candidate = *tr;
			auto candidateWorld = *worldTr;
			bool updated = candidate.SetLocalPosition(newPos);
			if (updated && rec.BodyType == ERigidBodyType::Dynamic && !rb->FreezeRotation)
				updated = candidate.SetLocalRotation(newRot);
			if (updated && TransformSystem::UpdateRootWorld(candidate, candidateWorld))
			{
				*tr = candidate;
				*worldTr = candidateWorld;
				// Store the exact decomposed ECS worldMatrix pose so the next SyncFromRegistry does not mistake
				// Euler/matrix round-trip epsilon for an external teleport and wake sleeping stacks.
				vec3 syncedPos(0.0f), syncedScale(1.0f);
				quat syncedRot(1.0f, 0.0f, 0.0f, 0.0f);
				DecomposeWorldMatrix(worldTr->worldMatrix, syncedPos, syncedRot, syncedScale);
				rec.LastSyncedPos = syncedPos;
				rec.LastSyncedRot = syncedRot;
			}
			else
			{
				rec.LastSyncedPos = newPos;
				rec.LastSyncedRot = newRot;
			}
			rec.LastSyncedLinVel = newLinVel;
			rec.LastSyncedAngVel = newAngVel;

			if (rec.BodyType == ERigidBodyType::Dynamic)
			{
				rb->LinearVelocity = newLinVel;
				rb->AngularVelocity = rb->FreezeRotation ? vec3(0.0f) : newAngVel;
				rb->IsSleeping = !isActive;
				rb->InverseInertiaLocal = PhysicsSystem::ComputeInverseInertiaLocal3D(
					rb->Mass, TryGetEnabledComponent<ColliderComponent>(world, entity), tr->scale);
			}
		}

		// 콜라이더 없이 RigidBodyComponent만 가진 Dynamic/Kinematic 엔티티는 최소 선형 적분 유지
		auto rbOnlyView = world.view<RigidBodyComponent, TransformComponent, WorldTransformComponent>();
		for (auto entity : rbOnlyView)
		{
			if (!IsComponentEnabled<RigidBodyComponent>(world, entity) || !IsEntityPhysicsActive(world, entity))
				continue;
			if (m_Impl->Bodies.contains(static_cast<uint32>(entity)))
				continue;
			const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
			if (hierarchy && hierarchy->parent != entt::null)
				continue;

			auto& rb = rbOnlyView.get<RigidBodyComponent>(entity);
			auto& tr = rbOnlyView.get<TransformComponent>(entity);
			auto& worldTr = rbOnlyView.get<WorldTransformComponent>(entity);
			if (rb.BodyType == ERigidBodyType::Static)
				continue;

			const vec3 force = rb.AccumulatedForce;
			const vec3 torque = rb.AccumulatedTorque;
			rb.AccumulatedForce = vec3(0.0f);
			rb.AccumulatedTorque = vec3(0.0f);

			if (rb.BodyType == ERigidBodyType::Kinematic)
			{
				if (!IsFiniteVec3(rb.LinearVelocity))
					continue;
				auto cand = tr;
				auto candWorld = worldTr;
				if (cand.SetLocalPosition(tr.position + rb.LinearVelocity * dt) && TransformSystem::UpdateRootWorld(cand, candWorld))
				{
					tr = cand;
					worldTr = candWorld;
				}
				continue;
			}

			if (!std::isfinite(rb.Mass) || rb.Mass <= 0.0f || !IsFiniteVec3(rb.LinearVelocity) || !IsFiniteVec3(force))
				continue;

			const vec3 accel = settings.Gravity3D * rb.GravityScale + force / rb.Mass;
			const f32 damp = static_cast<f32>(std::exp(-static_cast<double>(std::max(0.0f, rb.LinearDamping)) * dt));
			const vec3 vel = (rb.LinearVelocity + accel * dt) * damp;
			if (!IsFiniteVec3(vel))
				continue;

			auto cand = tr;
			auto candWorld = worldTr;
			if (cand.SetLocalPosition(tr.position + vel * dt) && TransformSystem::UpdateRootWorld(cand, candWorld))
			{
				if (!rb.FreezeRotation)
				{
					rb.InverseInertiaLocal = PhysicsSystem::ComputeInverseInertiaLocal3D(rb.Mass, nullptr, cand.scale);
					const quat rot = PhysicsSystem::IntegrateRotation3D(rb, cand.rotation, torque, dt);
					if (cand.SetLocalRotation(rot))
						TransformSystem::UpdateRootWorld(cand, candWorld);
				}
				tr = cand;
				worldTr = candWorld;
				rb.LinearVelocity = vel;
			}
		}
	}

	void JoltPhysicsWorld::PushBodyState(entt::entity entity, const vec3& position, const quat& rotation, const vec3& linearVelocity, const vec3& angularVelocity)
	{
		auto it = m_Impl->Bodies.find(static_cast<uint32>(entity));
		if (it == m_Impl->Bodies.end())
			return;

		auto& rec = it->second;
		auto& bodyInterface = m_Impl->System.GetBodyInterface();
		bodyInterface.SetPositionAndRotation(rec.BodyId, ToJoltRVec3(position), ToJoltQuat(rotation), JPH::EActivation::Activate);
		if (rec.BodyType != ERigidBodyType::Static)
			bodyInterface.SetLinearAndAngularVelocity(rec.BodyId, ToJoltVec3(linearVelocity), ToJoltVec3(angularVelocity));
		rec.LastSyncedPos = position;
		rec.LastSyncedRot = rotation;
		rec.LastSyncedLinVel = linearVelocity;
		rec.LastSyncedAngVel = angularVelocity;
	}

	bool JoltPhysicsWorld::RegisterHeightField(entt::entity entity, const JoltHeightFieldDesc& desc)
	{
		if (entity == entt::null || !desc.HeightSamples || desc.SampleCount < 4u)
			return false;

		const uint32 key = static_cast<uint32>(entity);
		m_Impl->RemoveBodyByKey(key);

		JPH::HeightFieldShapeSettings hfSettings(
			desc.HeightSamples,
			ToJoltVec3(desc.Origin),
			ToJoltVec3(desc.Scale),
			desc.SampleCount);
		hfSettings.mBlockSize = 2u;
		hfSettings.mBitsPerSample = 8u;

		auto shapeResult = hfSettings.Create();
		if (shapeResult.HasError())
			return false;

		JPH::BodyCreationSettings bcs(
			shapeResult.Get(),
			JPH::RVec3::sZero(),
			JPH::Quat::sIdentity(),
			JPH::EMotionType::Static,
			ObjectLayers::NON_MOVING);
		bcs.mUserData = EncodeEntityUserData(entity);
		bcs.mFriction = std::max(0.0f, desc.Friction);
		bcs.mRestitution = std::clamp(desc.Restitution, 0.0f, 1.0f);
		bcs.mCollisionGroup = JPH::CollisionGroup(m_Impl->GroupFilter, desc.CollisionLayer, desc.CollisionMask);

		const JPH::BodyID bodyId = m_Impl->System.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
		if (bodyId.IsInvalid())
			return false;

		BodyRecord rec{};
		rec.BodyId = bodyId;
		rec.BodyType = ERigidBodyType::Static;
		rec.CollisionLayer = desc.CollisionLayer;
		rec.CollisionMask = desc.CollisionMask;
		rec.IsCustomBody = true;
		rec.IsHeightField = true;
		rec.Friction = bcs.mFriction;
		rec.Restitution = bcs.mRestitution;
		m_Impl->Bodies[key] = rec;
		++m_Impl->HeightFieldCount;
		m_Impl->System.OptimizeBroadPhase();
		m_Impl->BroadPhaseOptimized = true;
		return true;
	}

	void JoltPhysicsWorld::UnregisterHeightField(entt::entity entity)
	{
		m_Impl->RemoveBodyByKey(static_cast<uint32>(entity));
	}

	bool JoltPhysicsWorld::RegisterConvexHullBody(entt::entity entity, const JoltConvexHullDesc& desc)
	{
		if (entity == entt::null || !desc.Points || desc.PointCount < 4u)
			return false;

		JPH::Array<JPH::Vec3> pts;
		pts.reserve(desc.PointCount);
		for (uint32 i = 0u; i < desc.PointCount; ++i)
			pts.push_back(ToJoltVec3(desc.Points[i]));

		JPH::ConvexHullShapeSettings hullSettings(pts);
		auto shapeResult = hullSettings.Create();
		if (shapeResult.HasError())
			return false;

		const uint32 key = static_cast<uint32>(entity);
		m_Impl->RemoveBodyByKey(key);

		const JPH::EMotionType motionType = (desc.BodyType == ERigidBodyType::Dynamic)
			? JPH::EMotionType::Dynamic
			: (desc.BodyType == ERigidBodyType::Kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static);
		const JPH::ObjectLayer layer = (motionType == JPH::EMotionType::Static) ? ObjectLayers::NON_MOVING : ObjectLayers::MOVING;

		JPH::BodyCreationSettings bcs(shapeResult.Get(), ToJoltRVec3(desc.Position), ToJoltQuat(desc.Rotation), motionType, layer);
		bcs.mUserData = EncodeEntityUserData(entity);
		bcs.mFriction = std::max(0.0f, desc.Friction);
		bcs.mRestitution = std::clamp(desc.Restitution, 0.0f, 1.0f);
		bcs.mCollisionGroup = JPH::CollisionGroup(m_Impl->GroupFilter, desc.CollisionLayer, desc.CollisionMask);
		if (motionType == JPH::EMotionType::Dynamic)
		{
			bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
			bcs.mMassPropertiesOverride.mMass = std::max(1.0e-4f, desc.Mass);
			bcs.mMotionQuality = desc.UseCCD ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
		}

		const JPH::BodyID bodyId = m_Impl->System.GetBodyInterface().CreateAndAddBody(
			bcs, motionType == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
		if (bodyId.IsInvalid())
			return false;

		BodyRecord rec{};
		rec.BodyId = bodyId;
		rec.BodyType = desc.BodyType;
		rec.CollisionLayer = desc.CollisionLayer;
		rec.CollisionMask = desc.CollisionMask;
		rec.IsCustomBody = true;
		rec.UseCCD = desc.UseCCD;
		rec.Mass = desc.Mass;
		rec.LastSyncedPos = desc.Position;
		rec.LastSyncedRot = desc.Rotation;
		m_Impl->Bodies[key] = rec;
		++m_Impl->PendingBroadphaseAdds;
		return true;
	}

	bool JoltPhysicsWorld::RegisterMeshBody(entt::entity entity, const JoltMeshColliderDesc& desc)
	{
		if (entity == entt::null || !desc.Vertices || desc.VertexCount < 3u || !desc.Indices || desc.IndexCount < 3u)
			return false;

		JPH::VertexList vertices;
		vertices.reserve(desc.VertexCount);
		for (uint32 i = 0u; i < desc.VertexCount; ++i)
			vertices.emplace_back(desc.Vertices[i].x, desc.Vertices[i].y, desc.Vertices[i].z);

		JPH::IndexedTriangleList triangles;
		const uint32 triCount = desc.IndexCount / 3u;
		triangles.reserve(triCount);
		for (uint32 i = 0u; i < triCount; ++i)
			triangles.emplace_back(desc.Indices[i * 3u], desc.Indices[i * 3u + 1u], desc.Indices[i * 3u + 2u]);

		JPH::MeshShapeSettings meshSettings(std::move(vertices), std::move(triangles));
		auto shapeResult = meshSettings.Create();
		if (shapeResult.HasError())
			return false;

		const uint32 key = static_cast<uint32>(entity);
		m_Impl->RemoveBodyByKey(key);

		JPH::BodyCreationSettings bcs(
			shapeResult.Get(),
			ToJoltRVec3(desc.Position),
			ToJoltQuat(desc.Rotation),
			JPH::EMotionType::Static,
			ObjectLayers::NON_MOVING);
		bcs.mUserData = EncodeEntityUserData(entity);
		bcs.mFriction = std::max(0.0f, desc.Friction);
		bcs.mRestitution = std::clamp(desc.Restitution, 0.0f, 1.0f);
		bcs.mCollisionGroup = JPH::CollisionGroup(m_Impl->GroupFilter, desc.CollisionLayer, desc.CollisionMask);

		const JPH::BodyID bodyId = m_Impl->System.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
		if (bodyId.IsInvalid())
			return false;

		BodyRecord rec{};
		rec.BodyId = bodyId;
		rec.BodyType = ERigidBodyType::Static;
		rec.CollisionLayer = desc.CollisionLayer;
		rec.CollisionMask = desc.CollisionMask;
		rec.IsCustomBody = true;
		rec.LastSyncedPos = desc.Position;
		rec.LastSyncedRot = desc.Rotation;
		m_Impl->Bodies[key] = rec;
		++m_Impl->PendingBroadphaseAdds;
		return true;
	}

	bool JoltPhysicsWorld::HasRegisteredHeightField() const
	{
		return m_Impl->HeightFieldCount > 0u;
	}

	uint64 JoltPhysicsWorld::CreateConstraint(const JoltConstraintDesc& desc)
	{
		const uint32 keyA = static_cast<uint32>(desc.EntityA);
		const uint32 keyB = static_cast<uint32>(desc.EntityB);
		auto itA = m_Impl->Bodies.find(keyA);
		auto itB = m_Impl->Bodies.find(keyB);
		if (itA == m_Impl->Bodies.end() || itB == m_Impl->Bodies.end())
			return 0u;

		JPH::TwoBodyConstraint* created = nullptr;
		auto& bodyInterface = m_Impl->System.GetBodyInterface();

		switch (desc.Type)
		{
		case EJoltConstraintType::Distance:
		{
			JPH::DistanceConstraintSettings s;
			s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
			s.mPoint1 = ToJoltRVec3(desc.AnchorA);
			s.mPoint2 = ToJoltRVec3(desc.AnchorB);
			s.mMinDistance = desc.MinLimit;
			s.mMaxDistance = desc.MaxLimit;
			created = bodyInterface.CreateConstraint(&s, itA->second.BodyId, itB->second.BodyId);
			break;
		}
		case EJoltConstraintType::Fixed:
		{
			JPH::FixedConstraintSettings s;
			s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
			s.mPoint1 = ToJoltRVec3(desc.AnchorA);
			s.mPoint2 = ToJoltRVec3(desc.AnchorB);
			created = bodyInterface.CreateConstraint(&s, itA->second.BodyId, itB->second.BodyId);
			break;
		}
		case EJoltConstraintType::Hinge:
		{
			JPH::HingeConstraintSettings s;
			s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
			s.mPoint1 = ToJoltRVec3(desc.AnchorA);
			s.mPoint2 = ToJoltRVec3(desc.AnchorB);
			const vec3 axis = glm::length(desc.Axis) > 1.0e-5f ? glm::normalize(desc.Axis) : vec3(0.0f, 1.0f, 0.0f);
			const vec3 normal = OrthogonalizeNormal(axis, desc.NormalAxis);
			s.mHingeAxis1 = s.mHingeAxis2 = ToJoltVec3(axis);
			s.mNormalAxis1 = s.mNormalAxis2 = ToJoltVec3(normal);
			s.mLimitsMin = desc.MinLimit;
			s.mLimitsMax = desc.MaxLimit;
			created = bodyInterface.CreateConstraint(&s, itA->second.BodyId, itB->second.BodyId);
			break;
		}
		case EJoltConstraintType::Slider:
		{
			JPH::SliderConstraintSettings s;
			s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
			s.mPoint1 = ToJoltRVec3(desc.AnchorA);
			s.mPoint2 = ToJoltRVec3(desc.AnchorB);
			const vec3 axis = glm::length(desc.Axis) > 1.0e-5f ? glm::normalize(desc.Axis) : vec3(1.0f, 0.0f, 0.0f);
			const vec3 normal = OrthogonalizeNormal(axis, desc.NormalAxis);
			s.mSliderAxis1 = s.mSliderAxis2 = ToJoltVec3(axis);
			s.mNormalAxis1 = s.mNormalAxis2 = ToJoltVec3(normal);
			s.mLimitsMin = desc.MinLimit;
			s.mLimitsMax = desc.MaxLimit;
			created = bodyInterface.CreateConstraint(&s, itA->second.BodyId, itB->second.BodyId);
			break;
		}
		case EJoltConstraintType::SixDOF:
		{
			JPH::SixDOFConstraintSettings s;
			s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
			s.mPosition1 = ToJoltRVec3(desc.AnchorA);
			s.mPosition2 = ToJoltRVec3(desc.AnchorB);
			auto setAxisLimit = [&](JPH::SixDOFConstraintSettings::EAxis axis, f32 lo, f32 hi)
			{
				if (lo >= hi) s.MakeFixedAxis(axis);
				else s.SetLimitedAxis(axis, lo, hi);
			};
			setAxisLimit(JPH::SixDOFConstraintSettings::TranslationX, desc.LinearLimitMin.x, desc.LinearLimitMax.x);
			setAxisLimit(JPH::SixDOFConstraintSettings::TranslationY, desc.LinearLimitMin.y, desc.LinearLimitMax.y);
			setAxisLimit(JPH::SixDOFConstraintSettings::TranslationZ, desc.LinearLimitMin.z, desc.LinearLimitMax.z);
			setAxisLimit(JPH::SixDOFConstraintSettings::RotationX, desc.AngularLimitMin.x, desc.AngularLimitMax.x);
			setAxisLimit(JPH::SixDOFConstraintSettings::RotationY, desc.AngularLimitMin.y, desc.AngularLimitMax.y);
			setAxisLimit(JPH::SixDOFConstraintSettings::RotationZ, desc.AngularLimitMin.z, desc.AngularLimitMax.z);
			created = bodyInterface.CreateConstraint(&s, itA->second.BodyId, itB->second.BodyId);
			break;
		}
		case EJoltConstraintType::SwingTwist:
		{
			JPH::SwingTwistConstraintSettings s;
			s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
			s.mPosition1 = ToJoltRVec3(desc.AnchorA);
			s.mPosition2 = ToJoltRVec3(desc.AnchorB);
			const vec3 twistAxis = glm::length(desc.Axis) > 1.0e-5f ? glm::normalize(desc.Axis) : vec3(0.0f, 1.0f, 0.0f);
			const vec3 planeAxis = OrthogonalizeNormal(twistAxis, desc.NormalAxis);
			s.mTwistAxis1 = s.mTwistAxis2 = ToJoltVec3(twistAxis);
			s.mPlaneAxis1 = s.mPlaneAxis2 = ToJoltVec3(planeAxis);
			s.mSwingType = JPH::ESwingType::Cone;
			s.mNormalHalfConeAngle = std::clamp(desc.SwingNormalHalfConeAngle, 0.0f, 3.14159f);
			s.mPlaneHalfConeAngle = std::clamp(desc.SwingPlaneHalfConeAngle, 0.0f, 3.14159f);
			s.mTwistMinAngle = std::clamp(desc.TwistMinAngle, -3.14159f, 3.14159f);
			s.mTwistMaxAngle = std::clamp(desc.TwistMaxAngle, s.mTwistMinAngle, 3.14159f);
			created = bodyInterface.CreateConstraint(&s, itA->second.BodyId, itB->second.BodyId);
			break;
		}
		}

		if (!created)
			return 0u;

		m_Impl->System.AddConstraint(created);
		const uint64 handle = m_Impl->NextCustomConstraintHandle++;
		CustomConstraintRecord rec{};
		rec.Type = desc.Type;
		rec.KeyA = keyA;
		rec.KeyB = keyB;
		rec.LocalAxisA = glm::length(desc.Axis) > 1.0e-5f ? glm::normalize(desc.Axis) : vec3(0.0f, 1.0f, 0.0f);
		rec.Constraint = created;
		m_Impl->CustomConstraints[handle] = std::move(rec);
		if (!desc.EnableCollision)
		{
			m_Impl->CustomConstraintNoCollidePairs[handle] = { keyA, keyB };
			m_Impl->RebuildDisabledCollisionPairs();
		}
		return handle;
	}

	void JoltPhysicsWorld::DestroyConstraint(uint64 constraintHandle)
	{
		auto it = m_Impl->CustomConstraints.find(constraintHandle);
		if (it == m_Impl->CustomConstraints.end())
			return;
		if (it->second.Constraint)
			m_Impl->System.RemoveConstraint(it->second.Constraint);
		m_Impl->CustomConstraints.erase(it);
		if (m_Impl->CustomConstraintNoCollidePairs.erase(constraintHandle) > 0u)
			m_Impl->RebuildDisabledCollisionPairs();
	}

	bool JoltPhysicsWorld::ConfigureConstraintMotor(uint64 constraintHandle, const PhysicsJointMotorSettings& settings)
	{
		auto it = m_Impl->CustomConstraints.find(constraintHandle);
		if (it == m_Impl->CustomConstraints.end() || !it->second.Constraint)
			return false;

		const auto& rec = it->second;
		const JPH::EMotorState motorState = ToJoltMotorState(settings.mode);
		const JPH::MotorSettings ms = ToJoltMotorSettings(settings);

		switch (rec.Type)
		{
		case EJoltConstraintType::Hinge:
		{
			auto* hinge = static_cast<JPH::HingeConstraint*>(rec.Constraint.GetPtr());
			hinge->GetMotorSettings() = ms;
			hinge->SetMotorState(motorState);
			break;
		}
		case EJoltConstraintType::SixDOF:
		{
			auto* sixDof = static_cast<JPH::SixDOFConstraint*>(rec.Constraint.GetPtr());
			constexpr JPH::SixDOFConstraintSettings::EAxis rotAxes[3] = {
				JPH::SixDOFConstraintSettings::RotationX,
				JPH::SixDOFConstraintSettings::RotationY,
				JPH::SixDOFConstraintSettings::RotationZ
			};
			for (auto axis : rotAxes)
			{
				sixDof->GetMotorSettings(axis) = ms;
				sixDof->SetMotorState(axis, motorState);
			}
			break;
		}
		case EJoltConstraintType::SwingTwist:
		{
			auto* st = static_cast<JPH::SwingTwistConstraint*>(rec.Constraint.GetPtr());
			st->GetSwingMotorSettings() = ms;
			st->GetTwistMotorSettings() = ms;
			st->SetSwingMotorState(motorState);
			st->SetTwistMotorState(motorState);
			break;
		}
		default:
			return false;
		}

		if (settings.mode != EPhysicsMotorMode::Off)
		{
			auto& bodyInterface = m_Impl->System.GetBodyInterface();
			if (auto itA = m_Impl->Bodies.find(rec.KeyA); itA != m_Impl->Bodies.end() && !itA->second.BodyId.IsInvalid())
				bodyInterface.ActivateBody(itA->second.BodyId);
			if (auto itB = m_Impl->Bodies.find(rec.KeyB); itB != m_Impl->Bodies.end() && !itB->second.BodyId.IsInvalid())
				bodyInterface.ActivateBody(itB->second.BodyId);
		}
		return true;
	}

	bool JoltPhysicsWorld::SetConstraintMotorTarget(uint64 constraintHandle, const PhysicsJointMotorTarget& target)
	{
		auto it = m_Impl->CustomConstraints.find(constraintHandle);
		if (it == m_Impl->CustomConstraints.end() || !it->second.Constraint)
			return false;

		const auto& rec = it->second;
		switch (rec.Type)
		{
		case EJoltConstraintType::Hinge:
		{
			auto* hinge = static_cast<JPH::HingeConstraint*>(rec.Constraint.GetPtr());
			if (std::isfinite(target.targetAngle))
				hinge->SetTargetAngle(target.targetAngle);
			if (std::isfinite(target.targetAngularVelocity))
				hinge->SetTargetAngularVelocity(target.targetAngularVelocity);
			break;
		}
		case EJoltConstraintType::SixDOF:
		{
			auto* sixDof = static_cast<JPH::SixDOFConstraint*>(rec.Constraint.GetPtr());
			sixDof->SetTargetOrientationBS(ToJoltQuat(target.targetOrientation));
			if (IsFiniteVec3(target.targetAngularVelocity3D))
				sixDof->SetTargetAngularVelocityCS(ToJoltVec3(target.targetAngularVelocity3D));
			break;
		}
		case EJoltConstraintType::SwingTwist:
		{
			auto* st = static_cast<JPH::SwingTwistConstraint*>(rec.Constraint.GetPtr());
			st->SetTargetOrientationBS(ToJoltQuat(target.targetOrientation));
			if (IsFiniteVec3(target.targetAngularVelocity3D))
				st->SetTargetAngularVelocityBS(ToJoltVec3(target.targetAngularVelocity3D));
			break;
		}
		default:
			return false;
		}

		auto& bodyInterface = m_Impl->System.GetBodyInterface();
		if (auto itA = m_Impl->Bodies.find(rec.KeyA); itA != m_Impl->Bodies.end() && !itA->second.BodyId.IsInvalid())
			bodyInterface.ActivateBody(itA->second.BodyId);
		if (auto itB = m_Impl->Bodies.find(rec.KeyB); itB != m_Impl->Bodies.end() && !itB->second.BodyId.IsInvalid())
			bodyInterface.ActivateBody(itB->second.BodyId);
		return true;
	}

	bool JoltPhysicsWorld::GetConstraintState(uint64 constraintHandle, PhysicsJointState3D& outState) const
	{
		outState = {};
		auto it = m_Impl->CustomConstraints.find(constraintHandle);
		if (it == m_Impl->CustomConstraints.end() || !it->second.Constraint)
			return false;

		const auto& rec = it->second;
		auto itA = m_Impl->Bodies.find(rec.KeyA);
		auto itB = m_Impl->Bodies.find(rec.KeyB);
		if (itA == m_Impl->Bodies.end() || itB == m_Impl->Bodies.end())
			return false;

		const auto& bodyInterface = m_Impl->System.GetBodyInterface();
		const quat rotA = FromJoltQuat(bodyInterface.GetRotation(itA->second.BodyId));
		const quat rotB = FromJoltQuat(bodyInterface.GetRotation(itB->second.BodyId));
		const vec3 omegaA = FromJoltVec3(bodyInterface.GetAngularVelocity(itA->second.BodyId));
		const vec3 omegaB = FromJoltVec3(bodyInterface.GetAngularVelocity(itB->second.BodyId));
		const vec3 relOmegaWorld = omegaB - omegaA;

		outState.valid = true;
		outState.type = static_cast<EPhysicsConstraint3DType>(rec.Type);
		outState.relativeRotation = glm::normalize(glm::inverse(rotA) * rotB);
		outState.relativeAngularVelocity = glm::inverse(rotA) * relOmegaWorld;

		switch (rec.Type)
		{
		case EJoltConstraintType::Hinge:
		{
			const auto* hinge = static_cast<const JPH::HingeConstraint*>(rec.Constraint.GetPtr());
			outState.hingeAngle = hinge->GetCurrentAngle();
			const vec3 worldAxis = rotA * rec.LocalAxisA;
			outState.hingeAngularVelocity = glm::dot(relOmegaWorld, worldAxis);
			outState.motorTorqueImpulse = rec.LocalAxisA * hinge->GetTotalLambdaMotor();
			break;
		}
		case EJoltConstraintType::SixDOF:
		{
			const auto* sixDof = static_cast<const JPH::SixDOFConstraint*>(rec.Constraint.GetPtr());
			outState.motorTorqueImpulse = FromJoltVec3(sixDof->GetTotalLambdaMotorRotation());
			break;
		}
		case EJoltConstraintType::SwingTwist:
		{
			const auto* st = static_cast<const JPH::SwingTwistConstraint*>(rec.Constraint.GetPtr());
			outState.motorTorqueImpulse = FromJoltVec3(st->GetTotalLambdaMotor());
			break;
		}
		default:
			break;
		}
		return true;
	}

	bool JoltPhysicsWorld::StepCharacterVirtual(
		entt::entity entity,
		const CharacterControllerComponent& kcc,
		const vec3& currentPosition,
		const vec3& desiredVelocity,
		const vec3& gravity,
		f32 dt,
		JoltCharacterStepResult& outResult)
	{
		if (entity == entt::null || !std::isfinite(dt) || dt <= 0.0f)
			return false;

		const uint32 key = static_cast<uint32>(entity);
		auto it = m_Impl->Characters.find(key);
		const bool needsCreate = (it == m_Impl->Characters.end()) ||
			std::abs(it->second.Height - kcc.Height) > 1.0e-3f ||
			std::abs(it->second.Radius - kcc.Radius) > 1.0e-3f ||
			glm::length(it->second.Center - kcc.Center) > 1.0e-3f ||
			std::abs(it->second.SlopeLimitDegrees - kcc.SlopeLimitDegrees) > 1.0e-2f;

		if (needsCreate)
		{
			const f32 radius = std::max(0.05f, kcc.Radius);
			const f32 halfCyl = std::max(0.01f, kcc.Height * 0.5f - radius);
			JPH::RefConst<JPH::Shape> capShape = JPH::RotatedTranslatedShapeSettings(
				ToJoltVec3(kcc.Center),
				JPH::Quat::sIdentity(),
				new JPH::CapsuleShape(halfCyl, radius)).Create().Get();

			JPH::CharacterVirtualSettings settings;
			settings.mShape = capShape;
			settings.mMaxSlopeAngle = JPH::DegreesToRadians(std::clamp(kcc.SlopeLimitDegrees, 1.0f, 89.0f));
			settings.mCharacterPadding = std::clamp(kcc.SkinWidth, 0.005f, 0.1f);
			settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -(kcc.Center.y - halfCyl));
			settings.mEnhancedInternalEdgeRemoval = true;

			CharacterRecord rec{};
			rec.Character = new JPH::CharacterVirtual(&settings, ToJoltRVec3(currentPosition), JPH::Quat::sIdentity(), EncodeEntityUserData(entity), &m_Impl->System);
			rec.Height = kcc.Height;
			rec.Radius = kcc.Radius;
			rec.Center = kcc.Center;
			rec.SlopeLimitDegrees = kcc.SlopeLimitDegrees;
			m_Impl->Characters[key] = std::move(rec);
			it = m_Impl->Characters.find(key);
		}

		auto* character = it->second.Character.GetPtr();
		const vec3 joltPos = FromJoltRVec3(character->GetPosition());
		if (glm::length(joltPos - currentPosition) > 0.02f)
			character->SetPosition(ToJoltRVec3(currentPosition));

		character->SetLinearVelocity(ToJoltVec3(desiredVelocity));

		JPH::CharacterVirtual::ExtendedUpdateSettings extSettings;
		extSettings.mStickToFloorStepDown = JPH::Vec3(0.0f, -std::max(0.15f, kcc.StepOffset + 0.1f), 0.0f);
		extSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, std::max(0.0f, kcc.StepOffset), 0.0f);
		extSettings.mWalkStairsMinStepForward = 0.02f;
		extSettings.mWalkStairsStepForwardTest = 0.15f;

		const auto bpFilter = m_Impl->System.GetDefaultBroadPhaseLayerFilter(ObjectLayers::MOVING);
		const auto objFilter = m_Impl->System.GetDefaultLayerFilter(ObjectLayers::MOVING);
		BamQueryBodyFilter bodyFilter(kcc.CollisionMask, false, entity);
		const JPH::ShapeFilter shapeFilter;

		character->ExtendedUpdate(
			dt,
			ToJoltVec3(gravity),
			extSettings,
			bpFilter,
			objFilter,
			bodyFilter,
			shapeFilter,
			m_Impl->TempAllocator);

		outResult.Position = FromJoltRVec3(character->GetPosition());
		outResult.Velocity = FromJoltVec3(character->GetLinearVelocity());
		const auto groundState = character->GetGroundState();
		outResult.IsGrounded = (groundState == JPH::CharacterBase::EGroundState::OnGround);
		outResult.IsOnSteepSlope = (groundState == JPH::CharacterBase::EGroundState::OnSteepGround);
		if (character->IsSupported())
		{
			const vec3 gn = FromJoltVec3(character->GetGroundNormal());
			outResult.GroundNormal = glm::dot(gn, gn) > 1.0e-6f ? glm::normalize(gn) : vec3(0.0f, 1.0f, 0.0f);
			outResult.GroundEntity = DecodeEntityUserData(character->GetGroundUserData());
		}
		else
		{
			outResult.GroundNormal = vec3(0.0f, 1.0f, 0.0f);
			outResult.GroundEntity = entt::null;
		}
		return true;
	}

	void JoltPhysicsWorld::RemoveCharacterVirtual(entt::entity entity)
	{
		m_Impl->Characters.erase(static_cast<uint32>(entity));
	}

	const std::vector<CollisionEvent>& JoltPhysicsWorld::GetFrameContacts() const
	{
		return m_Impl->ContactListener.FrameSolidContacts;
	}

	void JoltPhysicsWorld::CollectActiveTriggerPairs(
		const entt::registry& world,
		std::vector<std::pair<entt::entity, entt::entity>>& outPairs) const
	{
		outPairs.clear();
		std::unordered_set<uint64> uniquePairs;

		// 1. Jolt ContactListener가 스텝 중 수집한 센서 접촉 쌍
		{
			std::lock_guard<std::mutex> lock(m_Impl->ContactListener.ContactsMutex);
			for (uint64 key : m_Impl->ContactListener.ActiveSensorPairs)
				uniquePairs.insert(key);
		}

		// 2. Static-vs-Sensor 및 즉시 텔레포트된 바디-센서 겹침을 Jolt BVH CollideShape로 보완
		const auto& bodyInterface = m_Impl->System.GetBodyInterface();
		const auto& query = m_Impl->System.GetNarrowPhaseQuery();

		for (const auto& [key, rec] : m_Impl->Bodies)
		{
			if (!rec.IsSensor)
				continue;

			const entt::entity sensorEntity = static_cast<entt::entity>(key);
			const JPH::RefConst<JPH::Shape> shape = bodyInterface.GetShape(rec.BodyId);
			if (!shape)
				continue;

			const JPH::RMat44 comTransform = bodyInterface.GetCenterOfMassTransform(rec.BodyId);
			JPH::CollideShapeSettings settings;
			settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;

			class SensorOverlapFilter final : public JPH::BodyFilter
			{
			public:
				SensorOverlapFilter(entt::entity self, uint32 layer, uint32 mask)
					: m_Self(self), m_Layer(layer), m_Mask(mask)
				{
				}

				bool ShouldCollideLocked(const JPH::Body& inBody) const override
				{
					const entt::entity other = DecodeEntityUserData(inBody.GetUserData());
					if (other == m_Self)
						return false;
					const uint32 otherLayer = static_cast<uint32>(inBody.GetCollisionGroup().GetGroupID());
					const uint32 otherMask = static_cast<uint32>(inBody.GetCollisionGroup().GetSubGroupID());
					return ((m_Layer & otherMask) != 0u) && ((otherLayer & m_Mask) != 0u);
				}

			private:
				entt::entity m_Self;
				uint32 m_Layer;
				uint32 m_Mask;
			};

			JPH::ClosestHitPerBodyCollisionCollector<JPH::CollideShapeCollector> collector;
			SensorOverlapFilter filter(sensorEntity, rec.CollisionLayer, rec.CollisionMask);
			query.CollideShape(shape, JPH::Vec3::sReplicate(1.0f), comTransform, settings, comTransform.GetTranslation(), collector, {}, {}, filter);

			for (const auto& hit : collector.mHits)
			{
				const entt::entity otherEntity = DecodeEntityUserData(bodyInterface.GetUserData(hit.mBodyID2));
				if (otherEntity != entt::null && otherEntity != sensorEntity)
					uniquePairs.insert(MakeOrderedPairKey(static_cast<uint32>(sensorEntity), static_cast<uint32>(otherEntity)));
			}
		}

		// 3. KCC 캡슐 vs Jolt 센서 볼륨 겹침
		auto kccView = world.view<const CharacterControllerComponent, const WorldTransformComponent>();
		for (auto kccEntity : kccView)
		{
			if (!IsComponentEnabled<CharacterControllerComponent>(world, kccEntity) || !IsEntityPhysicsActive(world, kccEntity))
				continue;
			const auto& kcc = kccView.get<const CharacterControllerComponent>(kccEntity);
			const auto& kccTr = kccView.get<const WorldTransformComponent>(kccEntity);
			const vec3 worldPos = vec3(kccTr.worldMatrix[3]);

			const f32 radius = std::max(0.05f, kcc.Radius);
			const f32 halfCyl = std::max(0.01f, kcc.Height * 0.5f - radius);
			JPH::RefConst<JPH::Shape> capShape = new JPH::CapsuleShape(halfCyl, radius);
			const JPH::RMat44 comTransform = JPH::RMat44::sTranslation(ToJoltRVec3(worldPos + kcc.Center));

			class SensorOnlyFilter final : public JPH::BodyFilter
			{
			public:
				SensorOnlyFilter(entt::entity self, uint32 mask) : m_Self(self), m_Mask(mask) {}
				bool ShouldCollideLocked(const JPH::Body& inBody) const override
				{
					if (!inBody.IsSensor())
						return false;
					const entt::entity other = DecodeEntityUserData(inBody.GetUserData());
					if (other == m_Self)
						return false;
					const uint32 otherLayer = static_cast<uint32>(inBody.GetCollisionGroup().GetGroupID());
					return (otherLayer & m_Mask) != 0u;
				}
			private:
				entt::entity m_Self;
				uint32 m_Mask;
			};

			JPH::ClosestHitPerBodyCollisionCollector<JPH::CollideShapeCollector> collector;
			JPH::CollideShapeSettings settings;
			SensorOnlyFilter filter(kccEntity, kcc.CollisionMask);
			query.CollideShape(capShape, JPH::Vec3::sReplicate(1.0f), comTransform, settings, comTransform.GetTranslation(), collector, {}, {}, filter);

			for (const auto& hit : collector.mHits)
			{
				const entt::entity sensorEntity = DecodeEntityUserData(bodyInterface.GetUserData(hit.mBodyID2));
				if (sensorEntity != entt::null && sensorEntity != kccEntity)
					uniquePairs.insert(MakeOrderedPairKey(static_cast<uint32>(kccEntity), static_cast<uint32>(sensorEntity)));
			}
		}

		outPairs.reserve(uniquePairs.size());
		for (uint64 key : uniquePairs)
		{
			const auto a = static_cast<entt::entity>(static_cast<uint32>(key >> 32u));
			const auto b = static_cast<entt::entity>(static_cast<uint32>(key & 0xFFFFFFFFu));
			outPairs.emplace_back(a, b);
		}
	}

	bool JoltPhysicsWorld::Raycast(const Ray& ray, SceneRaycastHit& outHit, const RaycastQuery& query) const
	{
		outHit = {};
		if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance))
			return false;
		const f32 dirLenSq = glm::dot(ray.direction, ray.direction);
		if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-8f)
			return false;

		const vec3 dir = ray.direction / std::sqrt(dirLenSq);
		const f32 effectiveDist = std::min(query.maxDistance, kMaxQueryDistance);
		const JPH::RRayCast joltRay(ToJoltRVec3(ray.origin), ToJoltVec3(dir * effectiveDist));

		JPH::RayCastResult hitResult;
		BamQueryBodyFilter bodyFilter(query.layerMask, query.includeTrigger, query.ignoreEntity);
		if (!m_Impl->System.GetNarrowPhaseQuery().CastRay(joltRay, hitResult, {}, {}, bodyFilter))
			return false;

		JPH::BodyLockRead lock(m_Impl->System.GetBodyLockInterface(), hitResult.mBodyID);
		if (!lock.Succeeded())
			return false;

		const JPH::Body& body = lock.GetBody();
		const JPH::RVec3 hitPos = joltRay.GetPointOnRay(hitResult.mFraction);
		const JPH::Vec3 hitNormal = body.GetWorldSpaceSurfaceNormal(hitResult.mSubShapeID2, hitPos);

		outHit.Entity = DecodeEntityUserData(body.GetUserData());
		outHit.Hit.hasHit = true;
		outHit.Hit.distance = hitResult.mFraction * effectiveDist;
		outHit.Hit.point = FromJoltRVec3(hitPos);
		outHit.Hit.normal = FromJoltVec3(hitNormal);
		return true;
	}

	void JoltPhysicsWorld::RaycastAll(const Ray& ray, const RaycastQuery& query, std::vector<SceneRaycastHit>& outHits) const
	{
		if (query.maxDistance <= 0.0f || !std::isfinite(query.maxDistance))
			return;
		const f32 dirLenSq = glm::dot(ray.direction, ray.direction);
		if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-8f)
			return;

		const vec3 dir = ray.direction / std::sqrt(dirLenSq);
		const f32 effectiveDist = std::min(query.maxDistance, kMaxQueryDistance);
		const JPH::RRayCast joltRay(ToJoltRVec3(ray.origin), ToJoltVec3(dir * effectiveDist));

		JPH::RayCastSettings raySettings;
		raySettings.mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces;
		raySettings.mBackFaceModeConvex = JPH::EBackFaceMode::IgnoreBackFaces;
		raySettings.mTreatConvexAsSolid = true;

		JPH::ClosestHitPerBodyCollisionCollector<JPH::CastRayCollector> collector;
		BamQueryBodyFilter bodyFilter(query.layerMask, query.includeTrigger, query.ignoreEntity);
		m_Impl->System.GetNarrowPhaseQuery().CastRay(joltRay, raySettings, collector, {}, {}, bodyFilter);

		collector.Sort();
		for (const auto& res : collector.mHits)
		{
			JPH::BodyLockRead lock(m_Impl->System.GetBodyLockInterface(), res.mBodyID);
			if (!lock.Succeeded())
				continue;
			const JPH::Body& body = lock.GetBody();
			const JPH::RVec3 hitPos = joltRay.GetPointOnRay(res.mFraction);
			const JPH::Vec3 hitNormal = body.GetWorldSpaceSurfaceNormal(res.mSubShapeID2, hitPos);

			SceneRaycastHit item{};
			item.Entity = DecodeEntityUserData(body.GetUserData());
			item.Hit.hasHit = true;
			item.Hit.distance = res.mFraction * effectiveDist;
			item.Hit.point = FromJoltRVec3(hitPos);
			item.Hit.normal = FromJoltVec3(hitNormal);
			outHits.push_back(item);
		}
	}

	bool JoltPhysicsWorld::SweepSphere(const BoundingSphere& sphere, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query) const
	{
		if (!std::isfinite(sphere.radius) || sphere.radius <= 0.0f)
			return false;
		JPH::RefConst<JPH::Shape> shape = new JPH::SphereShape(std::max(0.001f, sphere.radius));
		return m_Impl->CastShapeClosest(shape, sphere.center, quat(1.0f, 0.0f, 0.0f, 0.0f), direction, outHit, query);
	}

	bool JoltPhysicsWorld::SweepBox(const BoundingBox& box, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query) const
	{
		const vec3 half = (box.max - box.min) * 0.5f;
		if (!IsFiniteVec3(half) || half.x <= 0.0f || half.y <= 0.0f || half.z <= 0.0f)
			return false;
		const f32 minHalf = std::min(half.x, std::min(half.y, half.z));
		const f32 convexRadius = std::min(JPH::cDefaultConvexRadius, minHalf * 0.5f);
		JPH::RefConst<JPH::Shape> shape = new JPH::BoxShape(ToJoltVec3(half), convexRadius);
		return m_Impl->CastShapeClosest(shape, (box.min + box.max) * 0.5f, quat(1.0f, 0.0f, 0.0f, 0.0f), direction, outHit, query);
	}

	bool JoltPhysicsWorld::SweepCapsule(const Capsule& capsule, const vec3& direction, SceneSweepHit& outHit, const SweepQuery& query) const
	{
		if (!capsule.IsValid() || capsule.radius <= 0.0f)
			return false;
		const vec3 center = (capsule.pointA + capsule.pointB) * 0.5f;
		const vec3 seg = capsule.pointB - capsule.pointA;
		const f32 segLen = glm::length(seg);
		JPH::RefConst<JPH::Shape> shape;
		quat rot(1.0f, 0.0f, 0.0f, 0.0f);
		if (segLen <= 1.0e-4f)
		{
			shape = new JPH::SphereShape(std::max(0.001f, capsule.radius));
		}
		else
		{
			shape = new JPH::CapsuleShape(segLen * 0.5f, std::max(0.001f, capsule.radius));
			rot = glm::rotation(vec3(0.0f, 1.0f, 0.0f), seg / segLen);
		}
		return m_Impl->CastShapeClosest(shape, center, rot, direction, outHit, query);
	}

	void JoltPhysicsWorld::SweepSphereAll(const BoundingSphere& sphere, const vec3& direction, const SweepQuery& query, std::vector<SceneSweepHit>& outHits) const
	{
		if (!std::isfinite(sphere.radius) || sphere.radius <= 0.0f)
			return;
		JPH::RefConst<JPH::Shape> shape = new JPH::SphereShape(std::max(0.001f, sphere.radius));
		m_Impl->CastShapeAll(shape, sphere.center, quat(1.0f, 0.0f, 0.0f, 0.0f), direction, query, outHits);
	}

	void JoltPhysicsWorld::SweepBoxAll(const BoundingBox& box, const vec3& direction, const SweepQuery& query, std::vector<SceneSweepHit>& outHits) const
	{
		const vec3 half = (box.max - box.min) * 0.5f;
		if (!IsFiniteVec3(half) || half.x <= 0.0f || half.y <= 0.0f || half.z <= 0.0f)
			return;
		const f32 minHalf = std::min(half.x, std::min(half.y, half.z));
		const f32 convexRadius = std::min(JPH::cDefaultConvexRadius, minHalf * 0.5f);
		JPH::RefConst<JPH::Shape> shape = new JPH::BoxShape(ToJoltVec3(half), convexRadius);
		m_Impl->CastShapeAll(shape, (box.min + box.max) * 0.5f, quat(1.0f, 0.0f, 0.0f, 0.0f), direction, query, outHits);
	}

	void JoltPhysicsWorld::SweepCapsuleAll(const Capsule& capsule, const vec3& direction, const SweepQuery& query, std::vector<SceneSweepHit>& outHits) const
	{
		if (!capsule.IsValid() || capsule.radius <= 0.0f)
			return;
		const vec3 center = (capsule.pointA + capsule.pointB) * 0.5f;
		const vec3 seg = capsule.pointB - capsule.pointA;
		const f32 segLen = glm::length(seg);
		JPH::RefConst<JPH::Shape> shape;
		quat rot(1.0f, 0.0f, 0.0f, 0.0f);
		if (segLen <= 1.0e-4f)
		{
			shape = new JPH::SphereShape(std::max(0.001f, capsule.radius));
		}
		else
		{
			shape = new JPH::CapsuleShape(segLen * 0.5f, std::max(0.001f, capsule.radius));
			rot = glm::rotation(vec3(0.0f, 1.0f, 0.0f), seg / segLen);
		}
		m_Impl->CastShapeAll(shape, center, rot, direction, query, outHits);
	}

	void JoltPhysicsWorld::OverlapSphereAll(const BoundingSphere& sphere, const OverlapQuery& query, std::vector<SceneOverlapHit>& outHits) const
	{
		if (!std::isfinite(sphere.radius) || sphere.radius <= 0.0f)
			return;
		JPH::RefConst<JPH::Shape> shape = new JPH::SphereShape(std::max(0.001f, sphere.radius));
		m_Impl->CollideShapeAll(shape, sphere.center, quat(1.0f, 0.0f, 0.0f, 0.0f), query, outHits);
	}

	void JoltPhysicsWorld::OverlapBoxAll(const BoundingBox& box, const OverlapQuery& query, std::vector<SceneOverlapHit>& outHits) const
	{
		const vec3 half = (box.max - box.min) * 0.5f;
		if (!IsFiniteVec3(half) || half.x <= 0.0f || half.y <= 0.0f || half.z <= 0.0f)
			return;
		const f32 minHalf = std::min(half.x, std::min(half.y, half.z));
		const f32 convexRadius = std::min(JPH::cDefaultConvexRadius, minHalf * 0.5f);
		JPH::RefConst<JPH::Shape> shape = new JPH::BoxShape(ToJoltVec3(half), convexRadius);
		m_Impl->CollideShapeAll(shape, (box.min + box.max) * 0.5f, quat(1.0f, 0.0f, 0.0f, 0.0f), query, outHits);
	}

	void JoltPhysicsWorld::OverlapCapsuleAll(const Capsule& capsule, const OverlapQuery& query, std::vector<SceneOverlapHit>& outHits) const
	{
		if (!capsule.IsValid() || capsule.radius <= 0.0f)
			return;
		const vec3 center = (capsule.pointA + capsule.pointB) * 0.5f;
		const vec3 seg = capsule.pointB - capsule.pointA;
		const f32 segLen = glm::length(seg);
		JPH::RefConst<JPH::Shape> shape;
		quat rot(1.0f, 0.0f, 0.0f, 0.0f);
		if (segLen <= 1.0e-4f)
		{
			shape = new JPH::SphereShape(std::max(0.001f, capsule.radius));
		}
		else
		{
			shape = new JPH::CapsuleShape(segLen * 0.5f, std::max(0.001f, capsule.radius));
			rot = glm::rotation(vec3(0.0f, 1.0f, 0.0f), seg / segLen);
		}
		m_Impl->CollideShapeAll(shape, center, rot, query, outHits);
	}

	uint64 JoltPhysicsWorld::CreateSoftBodySphere(const PhysicsSoftBodySphereDesc& desc)
	{
		const f32 radius = std::clamp(desc.radius, 0.08f, 10.0f);
		const uint32 subdivisions = std::clamp(desc.subdivisions, 1u, 2u);
		const f32 t = (1.0f + std::sqrt(5.0f)) * 0.5f;
		std::vector<vec3> dirs = {
			glm::normalize(vec3(-1.0f,  t,  0.0f)), glm::normalize(vec3( 1.0f,  t,  0.0f)),
			glm::normalize(vec3(-1.0f, -t,  0.0f)), glm::normalize(vec3( 1.0f, -t,  0.0f)),
			glm::normalize(vec3( 0.0f, -1.0f,  t)), glm::normalize(vec3( 0.0f,  1.0f,  t)),
			glm::normalize(vec3( 0.0f, -1.0f, -t)), glm::normalize(vec3( 0.0f,  1.0f, -t)),
			glm::normalize(vec3( t,  0.0f, -1.0f)), glm::normalize(vec3( t,  0.0f,  1.0f)),
			glm::normalize(vec3(-t,  0.0f, -1.0f)), glm::normalize(vec3(-t,  0.0f,  1.0f))
		};
		std::vector<uint32> tris = {
			0,11,5,  0,5,1,   0,1,7,   0,7,10,  0,10,11,
			1,5,9,   5,11,4,  11,10,2, 10,7,6,  7,1,8,
			3,9,4,   3,4,2,   3,2,6,   3,6,8,   3,8,9,
			4,9,5,   2,4,11,  6,2,10,  8,6,7,   9,8,1
		};
		for (uint32 sub = 0u; sub < subdivisions; ++sub)
		{
			std::unordered_map<uint64, uint32> midpointCache;
			auto getMid = [&](uint32 a, uint32 b) -> uint32
			{
				const uint64 key = (static_cast<uint64>(std::min(a, b)) << 32u) | std::max(a, b);
				if (const auto it = midpointCache.find(key); it != midpointCache.end()) return it->second;
				const uint32 idx = static_cast<uint32>(dirs.size());
				dirs.push_back(glm::normalize((dirs[a] + dirs[b]) * 0.5f));
				midpointCache.emplace(key, idx);
				return idx;
			};
			std::vector<uint32> nextTris;
			nextTris.reserve(tris.size() * 4u);
			for (size_t i = 0; i + 2 < tris.size(); i += 3)
			{
				const uint32 v0 = tris[i], v1 = tris[i + 1], v2 = tris[i + 2];
				const uint32 a = getMid(v0, v1), b = getMid(v1, v2), c = getMid(v2, v0);
				nextTris.insert(nextTris.end(), { v0, a, c,  v1, b, a,  v2, c, b,  a, b, c });
			}
			tris = std::move(nextTris);
		}
		for (size_t i = 0; i + 2 < tris.size(); i += 3)
		{
			const vec3& p0 = dirs[tris[i]], &p1 = dirs[tris[i + 1]], &p2 = dirs[tris[i + 2]];
			if (glm::dot(glm::cross(p1 - p0, p2 - p0), p0 + p1 + p2) < 0.0f)
				std::swap(tris[i + 1], tris[i + 2]);
		}

		JPH::Ref<JPH::SoftBodySharedSettings> shared = new JPH::SoftBodySharedSettings();
		const uint32 surfaceCount = static_cast<uint32>(dirs.size());
		const f32 vertexMass = std::max(0.01f, desc.totalMass / static_cast<f32>(surfaceCount + 2u));
		const f32 invMass = 1.0f / vertexMass;

		std::vector<vec3> restPositions;
		restPositions.reserve(surfaceCount);
		shared->mVertices.reserve(surfaceCount + 1u);
		for (uint32 i = 0u; i < surfaceCount; ++i)
		{
			const vec3 localPos = dirs[i] * radius;
			restPositions.push_back(localPos);
			shared->mVertices.push_back(JPH::SoftBodySharedSettings::Vertex(JPH::Float3(localPos.x, localPos.y, localPos.z), JPH::Float3(0.0f, 0.0f, 0.0f), invMass));
		}
		// 중심 코어 노드 추가(사면체 부피 제약 + 방사형 내부 뼈대 스프링)
		const uint32 centerIdx = surfaceCount;
		shared->mVertices.push_back(JPH::SoftBodySharedSettings::Vertex(JPH::Float3(0.0f, 0.0f, 0.0f), JPH::Float3(0.0f, 0.0f, 0.0f), invMass * 0.5f));

		for (size_t i = 0; i + 2 < tris.size(); i += 3)
		{
			const uint32 v0 = tris[i], v1 = tris[i + 1], v2 = tris[i + 2];
			shared->AddFace(JPH::SoftBodySharedSettings::Face(v0, v1, v2));
			// 양수 부피 보장: (v1-v0)x(v2-v0)가 바깥쪽이므로 center가 안쪽 -> (v0, v2, v1, center) 순서
			shared->mVolumeConstraints.push_back(JPH::SoftBodySharedSettings::Volume(v0, v2, v1, centerIdx, std::max(0.0f, desc.volumeCompliance)));
		}

		const f32 edgeComp = std::max(0.0f, desc.compliance);
		const JPH::SoftBodySharedSettings::VertexAttributes attrs(edgeComp, edgeComp * 1.35f, edgeComp * 3.0f);
		shared->CreateConstraints(&attrs, 1u, JPH::SoftBodySharedSettings::EBendType::Distance);
		for (uint32 i = 0u; i < surfaceCount; ++i)
			shared->mEdgeConstraints.push_back(JPH::SoftBodySharedSettings::Edge(i, centerIdx, edgeComp * 3.5f));
		shared->CalculateEdgeLengths();
		shared->CalculateVolumeConstraintVolumes();
		shared->Optimize();

		JPH::SoftBodyCreationSettings sbSettings(shared, ToJoltRVec3(desc.position), JPH::Quat::sIdentity(), ObjectLayers::MOVING);
		sbSettings.mNumIterations = std::clamp(desc.numIterations, 1u, 20u);
		sbSettings.mLinearDamping = std::max(0.0f, desc.linearDamping);
		sbSettings.mFriction = std::clamp(desc.friction, 0.0f, 2.0f);
		sbSettings.mRestitution = std::clamp(desc.restitution, 0.0f, 0.72f);
		sbSettings.mPressure = std::max(0.0f, desc.pressure);
		sbSettings.mGravityFactor = desc.gravityFactor;
		sbSettings.mVertexRadius = std::clamp(desc.vertexRadius, 0.0f, 0.15f);
		sbSettings.mAllowSleeping = desc.allowSleeping;
		sbSettings.mUpdatePosition = true;
		sbSettings.mMakeRotationIdentity = true;
		sbSettings.mUserData = (desc.ignoreEntity != entt::null) ? EncodeEntityUserData(desc.ignoreEntity) : 0ull;

		auto& bodyInterface = m_Impl->System.GetBodyInterface();
		const JPH::BodyID bodyId = bodyInterface.CreateAndAddSoftBody(sbSettings, JPH::EActivation::Activate);
		if (bodyId.IsInvalid())
			return 0u;

		const uint64 handle = m_Impl->NextSoftBodyHandle++;
		m_Impl->SoftBodies.emplace(handle, SoftBodyRecord{ bodyId, std::move(restPositions), surfaceCount });
		return handle;
	}

	void JoltPhysicsWorld::DestroySoftBody(uint64 softBodyHandle)
	{
		const auto it = m_Impl->SoftBodies.find(softBodyHandle);
		if (it == m_Impl->SoftBodies.end()) return;
		auto& bodyInterface = m_Impl->System.GetBodyInterface();
		if (!it->second.BodyId.IsInvalid())
		{
			if (bodyInterface.IsAdded(it->second.BodyId))
				bodyInterface.RemoveBody(it->second.BodyId);
			bodyInterface.DestroyBody(it->second.BodyId);
		}
		m_Impl->SoftBodies.erase(it);
	}

	bool JoltPhysicsWorld::DriveSoftBody(uint64 softBodyHandle, const vec3& targetCenter, const vec3& targetVelocity, f32 followStiffness, f32 followDamping, f32 gravityFactor, f32 dt)
	{
		const auto it = m_Impl->SoftBodies.find(softBodyHandle);
		if (it == m_Impl->SoftBodies.end() || dt <= 0.0f) return false;
		m_Impl->System.GetBodyInterface().ActivateBody(it->second.BodyId);

		JPH::BodyLockWrite lock(m_Impl->System.GetBodyLockInterface(), it->second.BodyId);
		if (!lock.Succeeded()) return false;
		JPH::Body& body = lock.GetBody();
		auto* mp = static_cast<JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
		if (!mp) return false;

		mp->SetGravityFactor(gravityFactor);
		if (followStiffness <= 0.0f && followDamping <= 0.0f)
			return true;

		const vec3 com = FromJoltRVec3(body.GetCenterOfMassPosition());
		auto& verts = mp->GetVertices();
		if (glm::length(targetCenter - com) > 2.5f)
		{
			lock.ReleaseLock();
			return TeleportSoftBody(softBodyHandle, targetCenter, targetVelocity);
		}

		// 코어 중심 노드만 강하게 추종하고 표면 노드는 약하게 가이드해 바닥·벽·천장·모서리에서 중력 처짐과 찌그러짐이 살아나게 한다.
		const uint32 count = static_cast<uint32>(verts.size());
		for (uint32 i = 0u; i < count; ++i)
		{
			auto& v = verts[i];
			const vec3 restLocal = (i < it->second.RestPositions.size()) ? it->second.RestPositions[i] : vec3(0.0f);
			const bool isCenter = (i >= it->second.SurfaceVertexCount);
			const f32 posWeight = isCenter ? 1.8f : (v.mHasContact ? 0.02f : 0.14f);
			const f32 velWeight = isCenter ? 1.4f : (v.mHasContact ? 0.05f : 0.25f);
			const vec3 curWorld = com + FromJoltVec3(v.mPosition);
			const vec3 curVel = FromJoltVec3(v.mVelocity);
			const vec3 targetWorld = targetCenter + restLocal;
			vec3 deltaV = ((targetWorld - curWorld) * (followStiffness * posWeight) + (targetVelocity - curVel) * (followDamping * velWeight)) * dt;
			const f32 maxDv = 45.0f * dt;
			const f32 dvLen = glm::length(deltaV);
			if (dvLen > maxDv && dvLen > 1e-5f) deltaV *= maxDv / dvLen;
			vec3 nextV = curVel + deltaV;
			const f32 spd = glm::length(nextV);
			if (spd > 80.0f) nextV *= 80.0f / spd;
			if (IsFiniteVec3(nextV))
				v.mVelocity = ToJoltVec3(nextV);
		}
		return true;
	}

	bool JoltPhysicsWorld::TeleportSoftBody(uint64 softBodyHandle, const vec3& position, const vec3& velocity)
	{
		const auto it = m_Impl->SoftBodies.find(softBodyHandle);
		if (it == m_Impl->SoftBodies.end()) return false;
		m_Impl->System.GetBodyInterface().SetPositionAndRotation(it->second.BodyId, ToJoltRVec3(position), JPH::Quat::sIdentity(), JPH::EActivation::Activate);
		JPH::BodyLockWrite lock(m_Impl->System.GetBodyLockInterface(), it->second.BodyId);
		if (!lock.Succeeded()) return false;
		auto* mp = static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
		if (!mp) return false;
		auto& verts = mp->GetVertices();
		for (size_t i = 0; i < verts.size(); ++i)
		{
			const vec3 restLocal = (i < it->second.RestPositions.size()) ? it->second.RestPositions[i] : vec3(0.0f);
			verts[i].mPosition = ToJoltVec3(restLocal);
			verts[i].mPreviousPosition = verts[i].mPosition;
			verts[i].mVelocity = ToJoltVec3(velocity);
		}
		return true;
	}

	bool JoltPhysicsWorld::ReadSoftBodyVertices(uint64 softBodyHandle, vec3& outCenter, std::vector<vec3>& outLocalPositions, std::vector<vec3>& outRestPositions) const
	{
		const auto it = m_Impl->SoftBodies.find(softBodyHandle);
		if (it == m_Impl->SoftBodies.end()) return false;
		JPH::BodyLockRead lock(m_Impl->System.GetBodyLockInterface(), it->second.BodyId);
		if (!lock.Succeeded()) return false;
		const JPH::Body& body = lock.GetBody();
		const auto* mp = static_cast<const JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
		if (!mp) return false;

		outCenter = FromJoltRVec3(body.GetCenterOfMassPosition());
		const auto& verts = mp->GetVertices();
		const uint32 n = std::min(it->second.SurfaceVertexCount, static_cast<uint32>(verts.size()));
		outLocalPositions.resize(n);
		for (uint32 i = 0u; i < n; ++i)
			outLocalPositions[i] = FromJoltVec3(verts[i].mPosition);
		outRestPositions = it->second.RestPositions;
		return n > 0u;
	}
}

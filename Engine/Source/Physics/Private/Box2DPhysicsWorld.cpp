#include <box2d/box2d.h>

#include "Box2DPhysicsWorld.h"
#include "Collider2DComponent.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "Joint2DComponent.h"
#include "RigidBody2DComponent.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace Engine
{
	namespace
	{
		constexpr f32 kMaxQueryDistance2D = 1.0e5f;

		inline void* EncodeEntityPtr(entt::entity entity)
		{
			return reinterpret_cast<void*>(static_cast<uintptr_t>(static_cast<uint32>(entity)) + 1u);
		}

		inline entt::entity DecodeEntityPtr(const void* ptr)
		{
			const uintptr_t raw = reinterpret_cast<uintptr_t>(ptr);
			if (raw == 0u)
				return entt::null;
			return static_cast<entt::entity>(static_cast<uint32>(raw - 1u));
		}

		inline uint64 MakeOrderedPairKey(uint32 a, uint32 b)
		{
			if (b < a)
				std::swap(a, b);
			return (static_cast<uint64>(a) << 32u) | static_cast<uint64>(b);
		}

		inline bool IsFiniteVec2(const vec2& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y);
		}

		inline bool IsEntityPhysicsActive2D(const entt::registry& world, entt::entity entity)
		{
			const auto* flag = world.try_get<FlagComponent>(entity);
			return !flag || (flag->IsActive() && !HasFlag(flag->flags, EEntityFlag::Paused) && !HasFlag(flag->flags, EEntityFlag::Dead));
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

		struct PlanarTransform2D
		{
			vec2 Position = vec2(0.0f);
			f32 AngleRadians = 0.0f;
			vec2 SignedScale = vec2(1.0f);
			f32 HalfHeight = 0.5f;
		};

		// 2D 평면 회전/스케일 유효성 검사 (Physics2DCheck의 out-of-plane / 비균일 스케일 계약 준수)
		bool TryExtractPlanarTransform2D(
			const entt::registry& world,
			entt::entity entity,
			const Collider2DComponent& col,
			PlanarTransform2D& outTr)
		{
			const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
			if (hierarchy && hierarchy->parent != entt::null)
				return false;

			const auto& worldTr = world.get<WorldTransformComponent>(entity);
			const glm::dmat4 m(worldTr.worldMatrix);
			const glm::dvec2 axisX(m[0]);
			const glm::dvec2 axisY(m[1]);
			const double lenX = glm::length(axisX);
			const double lenY = glm::length(axisY);
			constexpr double kTol = 1.0e-5;

			if (!std::isfinite(lenX) || !std::isfinite(lenY) || lenX <= 1.0e-6 || lenY <= 1.0e-6)
				return false;
			if (std::abs(m[0].z) > lenX * kTol || std::abs(m[1].z) > lenY * kTol)
				return false;

			const glm::dvec2 unitX = axisX / lenX;
			const glm::dvec2 unitY = axisY / lenY;
			if (std::abs(glm::dot(unitX, unitY)) > kTol)
				return false;

			// 원·캡슐은 균일 XY 스케일만 허용한다.
			if (!std::holds_alternative<Box2DShape>(col.GetShape()))
			{
				if (std::abs(lenX - lenY) > kTol * std::max(lenX, lenY))
					return false;
			}

			// TransformComponent의 부호 있는 스케일과 Z 각도 추출
			f32 angleRad = static_cast<f32>(std::atan2(unitX.y, unitX.x));
			vec2 signedScale(static_cast<f32>(lenX), static_cast<f32>(lenY));
			if (const auto* tr = world.try_get<TransformComponent>(entity))
			{
				angleRad = glm::radians(tr->eulerRotation.z);
				signedScale = vec2(tr->scale.x, tr->scale.y);
				if (std::abs(signedScale.x) <= 1.0e-6f || std::abs(signedScale.y) <= 1.0e-6f)
					return false;
			}

			outTr.Position = vec2(static_cast<f32>(m[3].x), static_cast<f32>(m[3].y));
			outTr.AngleRadians = angleRad;
			outTr.SignedScale = signedScale;
			if (!IsFiniteVec2(outTr.Position) || !std::isfinite(outTr.AngleRadians) || !IsFiniteVec2(outTr.SignedScale))
				return false;

			if (const auto* box = std::get_if<Box2DShape>(&col.GetShape()))
			{
				if (!box->HasValidParameters())
					return false;
				outTr.HalfHeight = box->Size.y * 0.5f * std::abs(signedScale.y);
			}
			else if (const auto* circle = std::get_if<Circle2DShape>(&col.GetShape()))
			{
				if (!circle->HasValidParameters())
					return false;
				outTr.HalfHeight = circle->Radius * std::abs(signedScale.y);
			}
			else if (const auto* cap = std::get_if<Capsule2DShape>(&col.GetShape()))
			{
				if (!cap->HasValidParameters())
					return false;
				outTr.HalfHeight = cap->Height * 0.5f * std::abs(signedScale.y);
			}
			return true;
		}

		uint64 ComputeShapeSignature2D(const Collider2DComponent& col, const vec2& signedScale)
		{
			uint64 h = 1469598103934665603ULL;
			h = HashCombine(h, static_cast<uint64>(col.GetShapeType()));
			h = HashCombine(h, HashFloat(col.GetOffset().x));
			h = HashCombine(h, HashFloat(col.GetOffset().y));
			h = HashCombine(h, HashFloat(signedScale.x));
			h = HashCombine(h, HashFloat(signedScale.y));
			if (const auto* box = std::get_if<Box2DShape>(&col.GetShape()))
			{
				h = HashCombine(h, HashFloat(box->Size.x));
				h = HashCombine(h, HashFloat(box->Size.y));
			}
			else if (const auto* circle = std::get_if<Circle2DShape>(&col.GetShape()))
			{
				h = HashCombine(h, HashFloat(circle->Radius));
			}
			else if (const auto* cap = std::get_if<Capsule2DShape>(&col.GetShape()))
			{
				h = HashCombine(h, HashFloat(cap->Radius));
				h = HashCombine(h, HashFloat(cap->Height));
			}
			return h;
		}

		f32 ComputeApproxInertia2D(const Collider2DComponent& col, const vec2& signedScale, f32 mass)
		{
			const vec2 absScale = glm::abs(signedScale);
			const vec2 offset = col.GetOffset() * signedScale;
			f32 localI = mass;
			if (const auto* box = std::get_if<Box2DShape>(&col.GetShape()))
			{
				const f32 w = box->Size.x * absScale.x;
				const f32 h = box->Size.y * absScale.y;
				localI = (1.0f / 12.0f) * mass * (w * w + h * h);
			}
			else if (const auto* circle = std::get_if<Circle2DShape>(&col.GetShape()))
			{
				const f32 r = circle->Radius * absScale.x;
				localI = 0.5f * mass * r * r;
			}
			else if (const auto* cap = std::get_if<Capsule2DShape>(&col.GetShape()))
			{
				const f32 w = cap->Radius * 2.0f * absScale.x;
				const f32 h = cap->Height * absScale.y;
				localI = (1.0f / 12.0f) * mass * (w * w + h * h);
			}
			const f32 parallel = mass * glm::dot(offset, offset);
			return std::max(1.0e-4f, localI + parallel);
		}

		struct BodyRecord2D
		{
			b2BodyId BodyId = b2_nullBodyId;
			b2ShapeId ShapeId = b2_nullShapeId;
			b2ChainId ChainId = b2_nullChainId;
			ERigidBodyType BodyType = ERigidBodyType::Static;
			uint64 ShapeSignature = 0u;
			uint32 CollisionLayer = 1u;
			uint32 CollisionMask = 0xFFFFFFFFu;
			bool IsSensor = false;
			bool FreezeRotation = false;
			bool IsCustomBody = false;
			bool IsOneWayPlatform = false;
			f32 OneWayTopY = 0.0f;
			f32 HalfHeight = 0.5f;
			bool DropThroughOneWay = false;
			f32 Mass = 1.0f;
			f32 Friction = 0.5f;
			f32 Restitution = 0.0f;
			f32 LinearDamping = 0.0f;
			f32 AngularDamping = 0.0f;
			f32 GravityScale = 1.0f;
			vec2 LastSyncedPos = vec2(0.0f);
			f32 LastSyncedAngle = 0.0f;
			vec2 LastSyncedLinVel = vec2(0.0f);
			f32 LastSyncedAngVel = 0.0f;
			vec2 PendingForce = vec2(0.0f);
			f32 PendingTorque = 0.0f;
			uint64 SeenFrame = 0u;
		};

		struct JointRecord2D
		{
			b2JointId JointId = b2_nullJointId;
			entt::entity EntityA = entt::null;
			entt::entity EntityB = entt::null;
			vec2 AnchorA = vec2(0.0f);
			vec2 AnchorB = vec2(0.0f);
			f32 RestLength = 1.0f;
			bool EnableCollision = false;
			uint64 SeenFrame = 0u;
		};
	}

	struct Box2DPhysicsWorld::Impl
	{
		b2WorldId WorldId = b2_nullWorldId;
		std::unordered_map<uint32, BodyRecord2D> Bodies;
		std::unordered_map<uint32, JointRecord2D> EcsJoints;
		std::vector<Box2DContactEvent> FrameContacts;
		std::vector<std::pair<entt::entity, entt::entity>> FrameSensorBegins;
		std::vector<std::pair<entt::entity, entt::entity>> FrameSensorEnds;
		uint64 SyncFrame = 0u;

		Impl()
		{
			b2WorldDef worldDef = b2DefaultWorldDef();
			worldDef.gravity = { 0.0f, -9.81f };
			worldDef.enableSleep = true;
			worldDef.enableContinuous = true;
			worldDef.contactHertz = 60.0f;
			worldDef.contactDampingRatio = 10.0f;
			worldDef.maxContactPushSpeed = 10.0f;
			WorldId = b2CreateWorld(&worldDef);
			b2World_SetPreSolveCallback(WorldId, &PreSolveCallback, this);
		}

		~Impl()
		{
			if (b2World_IsValid(WorldId))
				b2DestroyWorld(WorldId);
			WorldId = b2_nullWorldId;
		}

		static bool PreSolveCallback(b2ShapeId shapeIdA, b2ShapeId shapeIdB, b2Manifold* manifold, void* context)
		{
			auto* self = static_cast<Impl*>(context);
			if (!self || !manifold)
				return true;

			const entt::entity entityA = DecodeEntityPtr(b2Shape_GetUserData(shapeIdA));
			const entt::entity entityB = DecodeEntityPtr(b2Shape_GetUserData(shapeIdB));
			if (entityA == entt::null || entityB == entt::null)
				return true;

			const auto itA = self->Bodies.find(static_cast<uint32>(entityA));
			const auto itB = self->Bodies.find(static_cast<uint32>(entityB));
			if (itA == self->Bodies.end() || itB == self->Bodies.end())
				return true;

			const bool aIsOneWay = itA->second.IsOneWayPlatform;
			const bool bIsOneWay = itB->second.IsOneWayPlatform;
			if (!aIsOneWay && !bIsOneWay)
				return true;
			if (aIsOneWay && bIsOneWay)
				return true;

			const BodyRecord2D& platform = aIsOneWay ? itA->second : itB->second;
			const BodyRecord2D& visitor = aIsOneWay ? itB->second : itA->second;
			if (visitor.DropThroughOneWay)
				return false;

			// manifold->normal은 shapeA -> shapeB 방향이다.
			const b2Vec2 normalPlatformToVisitor = aIsOneWay
				? manifold->normal
				: b2Vec2{ -manifold->normal.x, -manifold->normal.y };

			// 플랫폼 윗면 법선(+Y)과 반대 방향(아래나 옆)에서 진입하면 통과시킨다.
			if (normalPlatformToVisitor.y < 0.5f)
				return false;

			const b2Vec2 visitorVel = b2Body_GetLinearVelocity(visitor.BodyId);
			if (visitorVel.y > 0.05f)
				return false;

			const b2Vec2 visitorPos = b2Body_GetPosition(visitor.BodyId);
			const f32 visitorFootY = visitorPos.y - visitor.HalfHeight;
			// 발바닥이 이미 플랫폼 상단보다 확실히 아래에 있으면 통과시킨다(아래에서 올라오다 걸림 방지).
			if (visitorFootY < platform.OneWayTopY - 0.15f)
				return false;

			return true;
		}

		void RemoveBodyByKey(uint32 key)
		{
			auto it = Bodies.find(key);
			if (it == Bodies.end())
				return;
			if (b2Body_IsValid(it->second.BodyId))
				b2DestroyBody(it->second.BodyId);
			Bodies.erase(it);
		}

		bool CreateOrRecreateEcsBody(
			entt::entity entity,
			const Collider2DComponent& col,
			const RigidBody2DComponent* rb,
			const PlanarTransform2D& tr)
		{
			const uint32 key = static_cast<uint32>(entity);
			RemoveBodyByKey(key);

			const auto& settings = col.GetSettings();
			const ERigidBodyType bodyType = rb ? rb->BodyType : ERigidBodyType::Static;

			b2BodyDef bodyDef = b2DefaultBodyDef();
			bodyDef.type = (bodyType == ERigidBodyType::Dynamic)
				? b2_dynamicBody
				: (bodyType == ERigidBodyType::Kinematic ? b2_kinematicBody : b2_staticBody);
			bodyDef.position = { tr.Position.x, tr.Position.y };
			bodyDef.rotation = b2MakeRot(tr.AngleRadians);
			bodyDef.userData = EncodeEntityPtr(entity);
			bodyDef.enableSleep = true;
			bodyDef.isAwake = true;

			if (rb && bodyType == ERigidBodyType::Dynamic)
			{
				bodyDef.linearVelocity = IsFiniteVec2(rb->LinearVelocity) ? b2Vec2{ rb->LinearVelocity.x, rb->LinearVelocity.y } : b2Vec2_zero;
				bodyDef.angularVelocity = (!rb->FreezeRotation && std::isfinite(rb->AngularVelocity)) ? rb->AngularVelocity : 0.0f;
				bodyDef.linearDamping = (std::isfinite(rb->LinearDamping) && rb->LinearDamping >= 0.0f) ? rb->LinearDamping : 0.0f;
				bodyDef.angularDamping = (std::isfinite(rb->AngularDamping) && rb->AngularDamping >= 0.0f) ? rb->AngularDamping : 0.0f;
				bodyDef.gravityScale = std::isfinite(rb->GravityScale) ? rb->GravityScale : 1.0f;
				bodyDef.fixedRotation = rb->FreezeRotation;
			}
			else if (rb && bodyType == ERigidBodyType::Kinematic)
			{
				bodyDef.linearVelocity = IsFiniteVec2(rb->LinearVelocity) ? b2Vec2{ rb->LinearVelocity.x, rb->LinearVelocity.y } : b2Vec2_zero;
			}

			const b2BodyId bodyId = b2CreateBody(WorldId, &bodyDef);
			if (!b2Body_IsValid(bodyId))
				return false;

			b2ShapeDef shapeDef = b2DefaultShapeDef();
			shapeDef.userData = EncodeEntityPtr(entity);
			shapeDef.density = 1.0f;
			shapeDef.material.friction = std::max(0.0f, settings.Friction);
			shapeDef.material.restitution = std::clamp(settings.Restitution, 0.0f, 1.0f);
			shapeDef.filter.categoryBits = static_cast<uint64_t>(settings.CollisionLayer);
			shapeDef.filter.maskBits = static_cast<uint64_t>(settings.CollisionMask);
			shapeDef.isSensor = settings.IsTrigger;
			shapeDef.enableSensorEvents = true;
			shapeDef.enableContactEvents = !settings.IsTrigger;
			shapeDef.enablePreSolveEvents = !settings.IsTrigger && (bodyType == ERigidBodyType::Dynamic);

			const vec2 localOffset = col.GetOffset() * tr.SignedScale;
			const vec2 absScale = glm::abs(tr.SignedScale);
			b2ShapeId shapeId = b2_nullShapeId;

			if (const auto* box = std::get_if<Box2DShape>(&col.GetShape()))
			{
				const f32 halfW = std::max(0.005f, box->Size.x * 0.5f * absScale.x);
				const f32 halfH = std::max(0.005f, box->Size.y * 0.5f * absScale.y);
				const b2Polygon poly = b2MakeOffsetBox(halfW, halfH, { localOffset.x, localOffset.y }, b2Rot_identity);
				shapeId = b2CreatePolygonShape(bodyId, &shapeDef, &poly);
			}
			else if (const auto* circle = std::get_if<Circle2DShape>(&col.GetShape()))
			{
				b2Circle c{};
				c.center = { localOffset.x, localOffset.y };
				c.radius = std::max(0.005f, circle->Radius * absScale.x);
				shapeId = b2CreateCircleShape(bodyId, &shapeDef, &c);
			}
			else if (const auto* cap = std::get_if<Capsule2DShape>(&col.GetShape()))
			{
				const f32 radius = std::max(0.005f, cap->Radius * absScale.x);
				const f32 halfSeg = std::max(0.0f, (cap->Height * 0.5f - cap->Radius) * absScale.y);
				if (halfSeg <= 1.0e-4f)
				{
					b2Circle c{};
					c.center = { localOffset.x, localOffset.y };
					c.radius = radius;
					shapeId = b2CreateCircleShape(bodyId, &shapeDef, &c);
				}
				else
				{
					b2Capsule c{};
					c.center1 = { localOffset.x, localOffset.y - halfSeg };
					c.center2 = { localOffset.x, localOffset.y + halfSeg };
					c.radius = radius;
					shapeId = b2CreateCapsuleShape(bodyId, &shapeDef, &c);
				}
			}

			if (!b2Shape_IsValid(shapeId))
			{
				b2DestroyBody(bodyId);
				return false;
			}

			// 명시적 Mass / RotationalInertia 반영
			if (rb && bodyType == ERigidBodyType::Dynamic)
			{
				const f32 safeMass = (std::isfinite(rb->Mass) && rb->Mass > 0.0f) ? rb->Mass : 1.0f;
				b2MassData massData{};
				massData.mass = safeMass;
				massData.center = { 0.0f, 0.0f };
				massData.rotationalInertia = rb->FreezeRotation ? 0.0f : ComputeApproxInertia2D(col, tr.SignedScale, safeMass);
				b2Body_SetMassData(bodyId, massData);
			}

			BodyRecord2D rec{};
			rec.BodyId = bodyId;
			rec.ShapeId = shapeId;
			rec.BodyType = bodyType;
			rec.ShapeSignature = ComputeShapeSignature2D(col, tr.SignedScale);
			rec.CollisionLayer = settings.CollisionLayer;
			rec.CollisionMask = settings.CollisionMask;
			rec.IsSensor = settings.IsTrigger;
			rec.FreezeRotation = rb ? rb->FreezeRotation : false;
			rec.HalfHeight = tr.HalfHeight;
			rec.DropThroughOneWay = rb ? rb->DropThroughOneWayPlatforms : false;
			rec.Mass = (rb && std::isfinite(rb->Mass) && rb->Mass > 0.0f) ? rb->Mass : 1.0f;
			rec.Friction = shapeDef.material.friction;
			rec.Restitution = shapeDef.material.restitution;
			rec.LinearDamping = bodyDef.linearDamping;
			rec.AngularDamping = bodyDef.angularDamping;
			rec.GravityScale = bodyDef.gravityScale;
			rec.LastSyncedPos = tr.Position;
			rec.LastSyncedAngle = tr.AngleRadians;
			rec.LastSyncedLinVel = (rb && IsFiniteVec2(rb->LinearVelocity)) ? rb->LinearVelocity : vec2(0.0f);
			rec.LastSyncedAngVel = (rb && std::isfinite(rb->AngularVelocity)) ? rb->AngularVelocity : 0.0f;
			rec.SeenFrame = SyncFrame;
			Bodies[key] = rec;
			return true;
		}

		void SyncEcsJoints(entt::registry& world)
		{
			auto jointView = world.view<Joint2DComponent>();
			for (auto entity : jointView)
			{
				if (!IsComponentEnabled<Joint2DComponent>(world, entity) || !IsEntityPhysicsActive2D(world, entity))
					continue;
				const auto& joint = jointView.get<Joint2DComponent>(entity);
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
					!b2Joint_IsValid(jIt->second.JointId) ||
					jIt->second.EntityB != joint.ConnectedEntity ||
					glm::length(jIt->second.AnchorA - joint.LocalAnchor) > 1.0e-4f ||
					glm::length(jIt->second.AnchorB - joint.ConnectedLocalAnchor) > 1.0e-4f ||
					std::abs(jIt->second.RestLength - joint.RestLength) > 1.0e-4f ||
					jIt->second.EnableCollision != joint.EnableCollision;

				if (needsCreate)
				{
					if (jIt != EcsJoints.end() && b2Joint_IsValid(jIt->second.JointId))
						b2DestroyJoint(jIt->second.JointId);

					b2DistanceJointDef def = b2DefaultDistanceJointDef();
					def.bodyIdA = itA->second.BodyId;
					def.bodyIdB = itB->second.BodyId;
					def.localAnchorA = { joint.LocalAnchor.x, joint.LocalAnchor.y };
					def.localAnchorB = { joint.ConnectedLocalAnchor.x, joint.ConnectedLocalAnchor.y };
					def.length = std::max(0.005f, joint.RestLength);
					def.enableSpring = false;
					def.collideConnected = joint.EnableCollision;

					const b2JointId jointId = b2CreateDistanceJoint(WorldId, &def);
					if (b2Joint_IsValid(jointId))
					{
						JointRecord2D rec{};
						rec.JointId = jointId;
						rec.EntityA = entity;
						rec.EntityB = joint.ConnectedEntity;
						rec.AnchorA = joint.LocalAnchor;
						rec.AnchorB = joint.ConnectedLocalAnchor;
						rec.RestLength = joint.RestLength;
						rec.EnableCollision = joint.EnableCollision;
						rec.SeenFrame = SyncFrame;
						EcsJoints[keyA] = rec;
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
					if (b2Joint_IsValid(it->second.JointId))
						b2DestroyJoint(it->second.JointId);
					it = EcsJoints.erase(it);
				}
				else
				{
					++it;
				}
			}
		}
	};

	Box2DPhysicsWorld::Box2DPhysicsWorld() : m_Impl(std::make_unique<Impl>()) {}
	Box2DPhysicsWorld::~Box2DPhysicsWorld() = default;
	Box2DPhysicsWorld::Box2DPhysicsWorld(Box2DPhysicsWorld&&) noexcept = default;
	Box2DPhysicsWorld& Box2DPhysicsWorld::operator=(Box2DPhysicsWorld&&) noexcept = default;

	void Box2DPhysicsWorld::SyncFromRegistry(entt::registry& world, const PhysicsSettings& settings, f32)
	{
		++m_Impl->SyncFrame;
		b2World_SetGravity(m_Impl->WorldId, { settings.Gravity2D.x, settings.Gravity2D.y });

		auto colView = world.view<Collider2DComponent, WorldTransformComponent>();
		for (auto entity : colView)
		{
			if (!IsComponentEnabled<Collider2DComponent>(world, entity) || !IsEntityPhysicsActive2D(world, entity))
				continue;

			const auto& col = colView.get<Collider2DComponent>(entity);
			const auto& colSettings = col.GetSettings();
			if (!colSettings.Enabled)
				continue;

			PlanarTransform2D planar{};
			if (!TryExtractPlanarTransform2D(world, entity, col, planar))
				continue;

			auto* rb = IsComponentEnabled<RigidBody2DComponent>(world, entity)
				? world.try_get<RigidBody2DComponent>(entity)
				: nullptr;
			const ERigidBodyType desiredType = rb ? rb->BodyType : ERigidBodyType::Static;
			const uint64 shapeSig = ComputeShapeSignature2D(col, planar.SignedScale);
			const bool desiredFreezeRot = rb ? rb->FreezeRotation : false;
			const f32 desiredMass = (rb && std::isfinite(rb->Mass) && rb->Mass > 0.0f) ? rb->Mass : 1.0f;

			const uint32 key = static_cast<uint32>(entity);
			auto it = m_Impl->Bodies.find(key);
			const bool needsRecreate = (it == m_Impl->Bodies.end()) ||
				!b2Body_IsValid(it->second.BodyId) ||
				it->second.IsCustomBody ||
				it->second.BodyType != desiredType ||
				it->second.ShapeSignature != shapeSig ||
				it->second.IsSensor != colSettings.IsTrigger ||
				it->second.FreezeRotation != desiredFreezeRot ||
				(desiredType == ERigidBodyType::Dynamic && std::abs(it->second.Mass - desiredMass) > 1.0e-4f);

			if (needsRecreate)
			{
				if (!m_Impl->CreateOrRecreateEcsBody(entity, col, rb, planar))
					continue;
				it = m_Impl->Bodies.find(key);
			}

			auto& rec = it->second;
			rec.SeenFrame = m_Impl->SyncFrame;
			rec.HalfHeight = planar.HalfHeight;
			rec.DropThroughOneWay = rb ? rb->DropThroughOneWayPlatforms : false;

			if (rec.CollisionLayer != colSettings.CollisionLayer || rec.CollisionMask != colSettings.CollisionMask)
			{
				rec.CollisionLayer = colSettings.CollisionLayer;
				rec.CollisionMask = colSettings.CollisionMask;
				b2Filter filter = b2DefaultFilter();
				filter.categoryBits = static_cast<uint64_t>(rec.CollisionLayer);
				filter.maskBits = static_cast<uint64_t>(rec.CollisionMask);
				b2Shape_SetFilter(rec.ShapeId, filter);
			}

			const f32 friction = std::max(0.0f, colSettings.Friction);
			if (std::abs(rec.Friction - friction) > 1.0e-4f)
			{
				rec.Friction = friction;
				b2Shape_SetFriction(rec.ShapeId, friction);
			}
			const f32 restitution = std::clamp(colSettings.Restitution, 0.0f, 1.0f);
			if (std::abs(rec.Restitution - restitution) > 1.0e-4f)
			{
				rec.Restitution = restitution;
				b2Shape_SetRestitution(rec.ShapeId, restitution);
			}

			const bool posChanged = glm::length(planar.Position - rec.LastSyncedPos) > 1.0e-4f;
			const bool angChanged = std::abs(planar.AngleRadians - rec.LastSyncedAngle) > 1.0e-4f;
			if (posChanged || angChanged)
			{
				b2Body_SetTransform(rec.BodyId, { planar.Position.x, planar.Position.y }, b2MakeRot(planar.AngleRadians));
				if (desiredType == ERigidBodyType::Dynamic)
					b2Body_SetAwake(rec.BodyId, true);
				rec.LastSyncedPos = planar.Position;
				rec.LastSyncedAngle = planar.AngleRadians;
			}

			if (rb && desiredType == ERigidBodyType::Dynamic)
			{
				if (std::isfinite(rb->GravityScale) && std::abs(rec.GravityScale - rb->GravityScale) > 1.0e-4f)
				{
					rec.GravityScale = rb->GravityScale;
					b2Body_SetGravityScale(rec.BodyId, rb->GravityScale);
				}
				if (std::isfinite(rb->LinearDamping) && rb->LinearDamping >= 0.0f && std::abs(rec.LinearDamping - rb->LinearDamping) > 1.0e-4f)
				{
					rec.LinearDamping = rb->LinearDamping;
					b2Body_SetLinearDamping(rec.BodyId, rb->LinearDamping);
				}
				if (std::isfinite(rb->AngularDamping) && rb->AngularDamping >= 0.0f && std::abs(rec.AngularDamping - rb->AngularDamping) > 1.0e-4f)
				{
					rec.AngularDamping = rb->AngularDamping;
					b2Body_SetAngularDamping(rec.BodyId, rb->AngularDamping);
				}
				if (IsFiniteVec2(rb->LinearVelocity) && glm::length(rb->LinearVelocity - rec.LastSyncedLinVel) > 1.0e-4f)
				{
					b2Body_SetLinearVelocity(rec.BodyId, { rb->LinearVelocity.x, rb->LinearVelocity.y });
					b2Body_SetAwake(rec.BodyId, true);
					rec.LastSyncedLinVel = rb->LinearVelocity;
				}
				if (!rb->FreezeRotation && std::isfinite(rb->AngularVelocity) && std::abs(rb->AngularVelocity - rec.LastSyncedAngVel) > 1.0e-4f)
				{
					b2Body_SetAngularVelocity(rec.BodyId, rb->AngularVelocity);
					b2Body_SetAwake(rec.BodyId, true);
					rec.LastSyncedAngVel = rb->AngularVelocity;
				}

				const vec2 force = rb->AccumulatedForce;
				const f32 torque = rb->AccumulatedTorque;
				rb->AccumulatedForce = vec2(0.0f);
				rb->AccumulatedTorque = 0.0f;
				rec.PendingForce = IsFiniteVec2(force) ? force : vec2(0.0f);
				rec.PendingTorque = (!rb->FreezeRotation && std::isfinite(torque)) ? torque : 0.0f;
			}
			else if (rb && desiredType == ERigidBodyType::Kinematic)
			{
				rb->AccumulatedForce = vec2(0.0f);
				rb->AccumulatedTorque = 0.0f;
				rec.PendingForce = vec2(0.0f);
				rec.PendingTorque = 0.0f;
				const vec2 linVel = IsFiniteVec2(rb->LinearVelocity) ? rb->LinearVelocity : vec2(0.0f);
				b2Body_SetLinearVelocity(rec.BodyId, { linVel.x, linVel.y });
				rec.LastSyncedLinVel = linVel;
			}

			if (auto* mutableCol = world.try_get<Collider2DComponent>(entity); mutableCol && mutableCol->IsDirty())
				mutableCol->ClearDirty();
		}

		// 제거되거나 비활성화된 ECS 바디 정리
		for (auto it = m_Impl->Bodies.begin(); it != m_Impl->Bodies.end(); )
		{
			if (!it->second.IsCustomBody && it->second.SeenFrame != m_Impl->SyncFrame)
			{
				if (b2Body_IsValid(it->second.BodyId))
					b2DestroyBody(it->second.BodyId);
				it = m_Impl->Bodies.erase(it);
			}
			else if (it->second.IsCustomBody && !world.valid(static_cast<entt::entity>(it->first)))
			{
				if (b2Body_IsValid(it->second.BodyId))
					b2DestroyBody(it->second.BodyId);
				it = m_Impl->Bodies.erase(it);
			}
			else
			{
				++it;
			}
		}

		m_Impl->SyncEcsJoints(world);
	}

	void Box2DPhysicsWorld::SyncCollidersForQuery(const entt::registry& world)
	{
		++m_Impl->SyncFrame;
		auto colView = world.view<const Collider2DComponent, const WorldTransformComponent>();
		for (auto entity : colView)
		{
			if (!IsComponentEnabled<Collider2DComponent>(world, entity) || !IsEntityPhysicsActive2D(world, entity))
				continue;

			const auto& col = colView.get<const Collider2DComponent>(entity);
			const auto& colSettings = col.GetSettings();
			if (!colSettings.Enabled)
				continue;

			PlanarTransform2D planar{};
			if (!TryExtractPlanarTransform2D(world, entity, col, planar))
				continue;

			const auto* rb = IsComponentEnabled<RigidBody2DComponent>(world, entity)
				? world.try_get<RigidBody2DComponent>(entity)
				: nullptr;
			const uint64 shapeSig = ComputeShapeSignature2D(col, planar.SignedScale);

			const uint32 key = static_cast<uint32>(entity);
			auto it = m_Impl->Bodies.find(key);
			if (it == m_Impl->Bodies.end() || !b2Body_IsValid(it->second.BodyId) ||
				(!it->second.IsCustomBody && (it->second.ShapeSignature != shapeSig || it->second.IsSensor != colSettings.IsTrigger)))
			{
				if (!m_Impl->CreateOrRecreateEcsBody(entity, col, rb, planar))
					continue;
				it = m_Impl->Bodies.find(key);
			}

			auto& rec = it->second;
			rec.SeenFrame = m_Impl->SyncFrame;
			if (glm::length(planar.Position - rec.LastSyncedPos) > 1.0e-4f ||
				std::abs(planar.AngleRadians - rec.LastSyncedAngle) > 1.0e-4f)
			{
				b2Body_SetTransform(rec.BodyId, { planar.Position.x, planar.Position.y }, b2MakeRot(planar.AngleRadians));
				rec.LastSyncedPos = planar.Position;
				rec.LastSyncedAngle = planar.AngleRadians;
			}
		}

		for (auto it = m_Impl->Bodies.begin(); it != m_Impl->Bodies.end(); )
		{
			if (!it->second.IsCustomBody && it->second.SeenFrame != m_Impl->SyncFrame)
			{
				if (b2Body_IsValid(it->second.BodyId))
					b2DestroyBody(it->second.BodyId);
				it = m_Impl->Bodies.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void Box2DPhysicsWorld::Step(entt::registry& world, const PhysicsSettings& settings, f32 dt)
	{
		if (!std::isfinite(dt) || dt <= 0.0f)
			return;

		SyncFromRegistry(world, settings, dt);

		// Box2D v3 runs narrowphase contact generation once per b2World_Step call.
		// Subdivide large dt (> 1/60s) into multiple b2World_Step calls so contacts forming mid-step are not missed.
		const int stepCount = std::clamp(static_cast<int>(std::ceil(dt * 60.0f)), 1, 16);
		const f32 stepDt = dt / static_cast<f32>(stepCount);
		const int subSteps = std::clamp(static_cast<int>(std::ceil(stepDt * 240.0f)), 4, 8);

		m_Impl->FrameContacts.clear();
		m_Impl->FrameSensorBegins.clear();
		m_Impl->FrameSensorEnds.clear();

		for (int stepIdx = 0; stepIdx < stepCount; ++stepIdx)
		{
			for (auto& [key, rec] : m_Impl->Bodies)
			{
				if (rec.BodyType != ERigidBodyType::Dynamic || !b2Body_IsValid(rec.BodyId))
					continue;
				if (glm::dot(rec.PendingForce, rec.PendingForce) > 1.0e-8f)
					b2Body_ApplyForceToCenter(rec.BodyId, { rec.PendingForce.x, rec.PendingForce.y }, true);
				if (std::abs(rec.PendingTorque) > 1.0e-8f)
					b2Body_ApplyTorque(rec.BodyId, rec.PendingTorque, true);
			}

			b2World_Step(m_Impl->WorldId, stepDt, subSteps);

			// Box2D v3 이벤트 수집 (각 스텝 누적)
			const b2ContactEvents contactEvents = b2World_GetContactEvents(m_Impl->WorldId);
			for (int i = 0; i < contactEvents.beginCount; ++i)
			{
				const auto& ev = contactEvents.beginEvents[i];
				if (!b2Shape_IsValid(ev.shapeIdA) || !b2Shape_IsValid(ev.shapeIdB))
					continue;
				const entt::entity eA = DecodeEntityPtr(b2Shape_GetUserData(ev.shapeIdA));
				const entt::entity eB = DecodeEntityPtr(b2Shape_GetUserData(ev.shapeIdB));
				if (eA == entt::null || eB == entt::null || eA == eB)
					continue;
				Box2DContactEvent out{};
				out.EntityA = eA;
				out.EntityB = eB;
				out.ContactNormal = vec2(ev.manifold.normal.x, ev.manifold.normal.y);
				if (ev.manifold.pointCount > 0)
					out.ContactPoint = vec2(ev.manifold.points[0].point.x, ev.manifold.points[0].point.y);
				out.IsBegin = true;
				m_Impl->FrameContacts.push_back(out);
			}
			for (int i = 0; i < contactEvents.endCount; ++i)
			{
				const auto& ev = contactEvents.endEvents[i];
				if (!b2Shape_IsValid(ev.shapeIdA) || !b2Shape_IsValid(ev.shapeIdB))
					continue;
				const entt::entity eA = DecodeEntityPtr(b2Shape_GetUserData(ev.shapeIdA));
				const entt::entity eB = DecodeEntityPtr(b2Shape_GetUserData(ev.shapeIdB));
				if (eA == entt::null || eB == entt::null || eA == eB)
					continue;
				Box2DContactEvent out{};
				out.EntityA = eA;
				out.EntityB = eB;
				out.IsBegin = false;
				m_Impl->FrameContacts.push_back(out);
			}

			const b2SensorEvents sensorEvents = b2World_GetSensorEvents(m_Impl->WorldId);
			for (int i = 0; i < sensorEvents.beginCount; ++i)
			{
				const auto& ev = sensorEvents.beginEvents[i];
				if (!b2Shape_IsValid(ev.sensorShapeId) || !b2Shape_IsValid(ev.visitorShapeId))
					continue;
				const entt::entity eA = DecodeEntityPtr(b2Shape_GetUserData(ev.sensorShapeId));
				const entt::entity eB = DecodeEntityPtr(b2Shape_GetUserData(ev.visitorShapeId));
				if (eA != entt::null && eB != entt::null && eA != eB)
					m_Impl->FrameSensorBegins.emplace_back(eA, eB);
			}
			for (int i = 0; i < sensorEvents.endCount; ++i)
			{
				const auto& ev = sensorEvents.endEvents[i];
				if (!b2Shape_IsValid(ev.sensorShapeId) || !b2Shape_IsValid(ev.visitorShapeId))
					continue;
				const entt::entity eA = DecodeEntityPtr(b2Shape_GetUserData(ev.sensorShapeId));
				const entt::entity eB = DecodeEntityPtr(b2Shape_GetUserData(ev.visitorShapeId));
				if (eA != entt::null && eB != entt::null && eA != eB)
					m_Impl->FrameSensorEnds.emplace_back(eA, eB);
			}
		}

		for (auto& [key, rec] : m_Impl->Bodies)
		{
			rec.PendingForce = vec2(0.0f);
			rec.PendingTorque = 0.0f;
		}

		// Box2D 결과를 ECS Transform/RigidBody2D로 역동기화
		for (auto& [key, rec] : m_Impl->Bodies)
		{
			if (rec.BodyType == ERigidBodyType::Static || !b2Body_IsValid(rec.BodyId))
				continue;

			const entt::entity entity = static_cast<entt::entity>(key);
			if (!world.valid(entity))
				continue;

			auto* tr = world.try_get<TransformComponent>(entity);
			auto* worldTr = world.try_get<WorldTransformComponent>(entity);
			auto* rb = world.try_get<RigidBody2DComponent>(entity);
			if (!tr || !worldTr || !rb)
				continue;

			const b2Transform xf = b2Body_GetTransform(rec.BodyId);
			const b2Vec2 vel = b2Body_GetLinearVelocity(rec.BodyId);
			const f32 angVel = b2Body_GetAngularVelocity(rec.BodyId);
			const f32 angleRad = b2Rot_GetAngle(xf.q);

			const vec2 newPos(xf.p.x, xf.p.y);
			const vec2 newVel(vel.x, vel.y);
			if (!IsFiniteVec2(newPos) || !IsFiniteVec2(newVel) || !std::isfinite(angleRad) || !std::isfinite(angVel))
				continue;

			rec.LastSyncedPos = newPos;
			rec.LastSyncedAngle = angleRad;
			rec.LastSyncedLinVel = newVel;
			rec.LastSyncedAngVel = angVel;

			auto candidate = *tr;
			auto candidateWorld = *worldTr;
			bool ok = candidate.SetLocalPosition(vec3(newPos.x, newPos.y, tr->position.z));
			if (ok && rec.BodyType == ERigidBodyType::Dynamic && !rb->FreezeRotation)
			{
				vec3 euler = candidate.eulerRotation;
				euler.z = glm::degrees(angleRad);
				ok = candidate.SetEulerRotation(euler);
			}
			if (ok && TransformSystem::UpdateRootWorld(candidate, candidateWorld))
			{
				*tr = candidate;
				*worldTr = candidateWorld;
			}

			if (rec.BodyType == ERigidBodyType::Dynamic)
			{
				rb->LinearVelocity = newVel;
				rb->AngularVelocity = rb->FreezeRotation ? 0.0f : angVel;
				const f32 inertia = b2Body_GetRotationalInertia(rec.BodyId);
				rb->InverseInertia = (rb->FreezeRotation || inertia <= 0.0f) ? 0.0f : (1.0f / inertia);
			}
		}

		// 콜라이더 없는 RigidBody2DComponent(Dynamic/Kinematic) 최소 적분
		auto rbOnlyView = world.view<RigidBody2DComponent, TransformComponent, WorldTransformComponent>();
		for (auto entity : rbOnlyView)
		{
			if (!IsComponentEnabled<RigidBody2DComponent>(world, entity) || !IsEntityPhysicsActive2D(world, entity))
				continue;
			if (m_Impl->Bodies.contains(static_cast<uint32>(entity)))
				continue;
			const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
			if (hierarchy && hierarchy->parent != entt::null)
				continue;

			auto& rb = rbOnlyView.get<RigidBody2DComponent>(entity);
			auto& tr = rbOnlyView.get<TransformComponent>(entity);
			auto& worldTr = rbOnlyView.get<WorldTransformComponent>(entity);
			if (rb.BodyType == ERigidBodyType::Static)
				continue;

			const vec2 force = rb.AccumulatedForce;
			const f32 torque = rb.AccumulatedTorque;
			rb.AccumulatedForce = vec2(0.0f);
			rb.AccumulatedTorque = 0.0f;

			if (rb.BodyType == ERigidBodyType::Kinematic)
			{
				if (!IsFiniteVec2(rb.LinearVelocity))
					continue;
				auto cand = tr;
				auto candWorld = worldTr;
				if (cand.SetLocalPosition(tr.position + vec3(rb.LinearVelocity * dt, 0.0f)) &&
					TransformSystem::UpdateRootWorld(cand, candWorld))
				{
					tr = cand;
					worldTr = candWorld;
				}
				continue;
			}

			if (!std::isfinite(rb.Mass) || rb.Mass <= 0.0f || !IsFiniteVec2(rb.LinearVelocity) || !IsFiniteVec2(force))
				continue;

			const vec2 accel = settings.Gravity2D * rb.GravityScale + force / rb.Mass;
			const f32 damp = static_cast<f32>(std::exp(-static_cast<double>(std::max(0.0f, rb.LinearDamping)) * dt));
			const vec2 vel = (rb.LinearVelocity + accel * dt) * damp;
			if (!IsFiniteVec2(vel))
				continue;

			auto cand = tr;
			auto candWorld = worldTr;
			if (cand.SetLocalPosition(tr.position + vec3(vel * dt, 0.0f)) &&
				TransformSystem::UpdateRootWorld(cand, candWorld))
			{
				if (!rb.FreezeRotation && std::isfinite(torque))
				{
					const f32 invI = rb.InverseInertia > 0.0f ? rb.InverseInertia : (1.0f / std::max(1.0e-4f, rb.Mass));
					const f32 angDamp = static_cast<f32>(std::exp(-static_cast<double>(std::max(0.0f, rb.AngularDamping)) * dt));
					rb.AngularVelocity = (rb.AngularVelocity + torque * invI * dt) * angDamp;
					vec3 euler = cand.eulerRotation;
					euler.z += glm::degrees(rb.AngularVelocity * dt);
					if (cand.SetEulerRotation(euler))
						TransformSystem::UpdateRootWorld(cand, candWorld);
				}
				tr = cand;
				worldTr = candWorld;
				rb.LinearVelocity = vel;
			}
		}
	}

	void Box2DPhysicsWorld::PushBodyState(entt::entity entity, const vec2& position, f32 angleRadians, const vec2& linearVelocity, f32 angularVelocity)
	{
		auto it = m_Impl->Bodies.find(static_cast<uint32>(entity));
		if (it == m_Impl->Bodies.end() || !b2Body_IsValid(it->second.BodyId))
			return;
		auto& rec = it->second;
		b2Body_SetTransform(rec.BodyId, { position.x, position.y }, b2MakeRot(angleRadians));
		if (rec.BodyType != ERigidBodyType::Static)
		{
			b2Body_SetLinearVelocity(rec.BodyId, { linearVelocity.x, linearVelocity.y });
			b2Body_SetAngularVelocity(rec.BodyId, angularVelocity);
		}
		rec.LastSyncedPos = position;
		rec.LastSyncedAngle = angleRadians;
		rec.LastSyncedLinVel = linearVelocity;
		rec.LastSyncedAngVel = angularVelocity;
	}

	bool Box2DPhysicsWorld::RegisterChain(entt::entity entity, const Box2DChainDesc& desc)
	{
		if (entity == entt::null || !desc.Points || desc.PointCount < 2u)
			return false;

		std::vector<b2Vec2> pts;
		if (desc.IsLoop)
		{
			if (desc.PointCount < 4u)
				return false;
			pts.reserve(desc.PointCount);
			for (uint32 i = 0u; i < desc.PointCount; ++i)
				pts.push_back({ desc.Points[i].x, desc.Points[i].y });
		}
		else
		{
			// Box2D v3 개방형 체인은 첫/끝 세그먼트가 ghost 정점이므로 양 끝에 외삽 ghost 정점을 추가한다.
			pts.reserve(desc.PointCount + 2u);
			const vec2 g0 = desc.Points[0] + (desc.Points[0] - desc.Points[1]);
			pts.push_back({ g0.x, g0.y });
			for (uint32 i = 0u; i < desc.PointCount; ++i)
				pts.push_back({ desc.Points[i].x, desc.Points[i].y });
			const vec2 g1 = desc.Points[desc.PointCount - 1u] + (desc.Points[desc.PointCount - 1u] - desc.Points[desc.PointCount - 2u]);
			pts.push_back({ g1.x, g1.y });
		}

		if (pts.size() < 4u)
			return false;

		const uint32 key = static_cast<uint32>(entity);
		m_Impl->RemoveBodyByKey(key);

		b2BodyDef bodyDef = b2DefaultBodyDef();
		bodyDef.type = b2_staticBody;
		bodyDef.userData = EncodeEntityPtr(entity);
		const b2BodyId bodyId = b2CreateBody(m_Impl->WorldId, &bodyDef);
		if (!b2Body_IsValid(bodyId))
			return false;

		b2SurfaceMaterial material = b2DefaultSurfaceMaterial();
		material.friction = std::max(0.0f, desc.Friction);
		material.restitution = std::clamp(desc.Restitution, 0.0f, 1.0f);

		b2ChainDef chainDef = b2DefaultChainDef();
		chainDef.userData = EncodeEntityPtr(entity);
		chainDef.points = pts.data();
		chainDef.count = static_cast<int>(pts.size());
		chainDef.materials = &material;
		chainDef.materialCount = 1;
		chainDef.isLoop = desc.IsLoop;
		chainDef.filter.categoryBits = static_cast<uint64_t>(desc.CollisionLayer);
		chainDef.filter.maskBits = static_cast<uint64_t>(desc.CollisionMask);
		chainDef.enableSensorEvents = true;

		const b2ChainId chainId = b2CreateChain(bodyId, &chainDef);
		if (!b2Chain_IsValid(chainId))
		{
			b2DestroyBody(bodyId);
			return false;
		}

		// 체인 세그먼트에도 userData 설정 (b2World_CastRay / b2World_OverlapAABB / PreSolve 식별용)
		const int segCount = b2Chain_GetSegmentCount(chainId);
		if (segCount > 0)
		{
			std::vector<b2ShapeId> segs(static_cast<size_t>(segCount));
			const int got = b2Chain_GetSegments(chainId, segs.data(), segCount);
			for (int i = 0; i < got; ++i)
			{
				b2Shape_SetUserData(segs[static_cast<size_t>(i)], EncodeEntityPtr(entity));
			}
		}

		BodyRecord2D rec{};
		rec.BodyId = bodyId;
		rec.ChainId = chainId;
		rec.BodyType = ERigidBodyType::Static;
		rec.CollisionLayer = desc.CollisionLayer;
		rec.CollisionMask = desc.CollisionMask;
		rec.IsCustomBody = true;
		rec.IsOneWayPlatform = desc.IsOneWayPlatform;
		rec.OneWayTopY = desc.OneWayTopY;
		rec.Friction = material.friction;
		rec.Restitution = material.restitution;
		m_Impl->Bodies[key] = rec;
		return true;
	}

	void Box2DPhysicsWorld::UnregisterChain(entt::entity entity)
	{
		m_Impl->RemoveBodyByKey(static_cast<uint32>(entity));
	}

	bool Box2DPhysicsWorld::RegisterOneWayPlatform(entt::entity entity, const Box2DOneWayPlatformDesc& desc)
	{
		if (entity == entt::null || !IsFiniteVec2(desc.Center) || !IsFiniteVec2(desc.HalfExtents) ||
			desc.HalfExtents.x <= 0.0f || desc.HalfExtents.y <= 0.0f)
			return false;

		const uint32 key = static_cast<uint32>(entity);
		m_Impl->RemoveBodyByKey(key);

		b2BodyDef bodyDef = b2DefaultBodyDef();
		bodyDef.type = b2_staticBody;
		bodyDef.position = { desc.Center.x, desc.Center.y };
		bodyDef.userData = EncodeEntityPtr(entity);
		const b2BodyId bodyId = b2CreateBody(m_Impl->WorldId, &bodyDef);
		if (!b2Body_IsValid(bodyId))
			return false;

		b2ShapeDef shapeDef = b2DefaultShapeDef();
		shapeDef.userData = EncodeEntityPtr(entity);
		shapeDef.material.friction = std::max(0.0f, desc.Friction);
		shapeDef.material.restitution = std::clamp(desc.Restitution, 0.0f, 1.0f);
		shapeDef.filter.categoryBits = static_cast<uint64_t>(desc.CollisionLayer);
		shapeDef.filter.maskBits = static_cast<uint64_t>(desc.CollisionMask);
		shapeDef.enableContactEvents = true;
		shapeDef.enablePreSolveEvents = true;

		const b2Polygon box = b2MakeBox(std::max(0.005f, desc.HalfExtents.x), std::max(0.005f, desc.HalfExtents.y));
		const b2ShapeId shapeId = b2CreatePolygonShape(bodyId, &shapeDef, &box);
		if (!b2Shape_IsValid(shapeId))
		{
			b2DestroyBody(bodyId);
			return false;
		}

		BodyRecord2D rec{};
		rec.BodyId = bodyId;
		rec.ShapeId = shapeId;
		rec.BodyType = ERigidBodyType::Static;
		rec.CollisionLayer = desc.CollisionLayer;
		rec.CollisionMask = desc.CollisionMask;
		rec.IsCustomBody = true;
		rec.IsOneWayPlatform = true;
		rec.OneWayTopY = desc.Center.y + desc.HalfExtents.y;
		rec.HalfHeight = desc.HalfExtents.y;
		rec.Friction = shapeDef.material.friction;
		rec.Restitution = shapeDef.material.restitution;
		rec.LastSyncedPos = desc.Center;
		m_Impl->Bodies[key] = rec;
		return true;
	}

	void Box2DPhysicsWorld::UnregisterOneWayPlatform(entt::entity entity)
	{
		m_Impl->RemoveBodyByKey(static_cast<uint32>(entity));
	}

	bool Box2DPhysicsWorld::Raycast(vec2 origin, vec2 direction, f32 maxDistance, SceneRaycastHit& outHit, const RaycastQuery& query) const
	{
		outHit = {};
		if (!IsFiniteVec2(origin) || !IsFiniteVec2(direction) || !std::isfinite(maxDistance) || maxDistance <= 0.0f)
			return false;
		const f32 lenSq = glm::dot(direction, direction);
		if (!std::isfinite(lenSq) || lenSq <= 1.0e-8f)
			return false;

		const vec2 dir = direction / std::sqrt(lenSq);
		const f32 effectiveDist = std::min(maxDistance, kMaxQueryDistance2D);
		const b2Vec2 b2Origin{ origin.x, origin.y };
		const b2Vec2 b2Translation{ dir.x * effectiveDist, dir.y * effectiveDist };

		b2QueryFilter filter = b2DefaultQueryFilter();
		filter.categoryBits = 0xFFFFFFFFFFFFFFFFULL;
		filter.maskBits = static_cast<uint64_t>(query.layerMask);

		struct RayContext
		{
			const RaycastQuery* Query = nullptr;
			f32 EffectiveDist = 0.0f;
			bool HasHit = false;
			f32 BestFraction = 1.0f;
			SceneRaycastHit BestHit{};
		};

		RayContext ctx{ &query, effectiveDist, false, 2.0f, {} };
		b2World_CastRay(
			m_Impl->WorldId,
			b2Origin,
			b2Translation,
			filter,
			[](b2ShapeId shapeId, b2Vec2 point, b2Vec2 normal, float fraction, void* rawCtx) -> float
			{
				auto* c = static_cast<RayContext*>(rawCtx);
				if (!b2Shape_IsValid(shapeId))
					return -1.0f;
				const entt::entity entity = DecodeEntityPtr(b2Shape_GetUserData(shapeId));
				if (entity == entt::null || entity == c->Query->ignoreEntity)
					return -1.0f;
				if (!c->Query->includeTrigger && b2Shape_IsSensor(shapeId))
					return -1.0f;
				if (fraction <= c->BestFraction)
				{
					c->HasHit = true;
					c->BestFraction = fraction;
					c->BestHit.Entity = entity;
					c->BestHit.Hit.hasHit = true;
					c->BestHit.Hit.distance = fraction * c->EffectiveDist;
					c->BestHit.Hit.point = vec3(point.x, point.y, 0.0f);
					c->BestHit.Hit.normal = vec3(normal.x, normal.y, 0.0f);
				}
				return fraction;
			},
			&ctx);

		if (ctx.HasHit)
		{
			outHit = ctx.BestHit;
			return true;
		}
		return false;
	}

	void Box2DPhysicsWorld::OverlapAABB(vec2 minPt, vec2 maxPt, const OverlapQuery& query, std::vector<entt::entity>& outEntities) const
	{
		outEntities.clear();
		if (!IsFiniteVec2(minPt) || !IsFiniteVec2(maxPt))
			return;

		const b2AABB aabb{
			{ std::min(minPt.x, maxPt.x), std::min(minPt.y, maxPt.y) },
			{ std::max(minPt.x, maxPt.x), std::max(minPt.y, maxPt.y) }
		};
		b2QueryFilter filter = b2DefaultQueryFilter();
		filter.categoryBits = 0xFFFFFFFFFFFFFFFFULL;
		filter.maskBits = static_cast<uint64_t>(query.layerMask);

		struct OverlapContext
		{
			const OverlapQuery* Query = nullptr;
			std::unordered_set<uint32> Seen;
			std::vector<entt::entity>* Out = nullptr;
		};

		OverlapContext ctx{ &query, {}, &outEntities };
		b2World_OverlapAABB(
			m_Impl->WorldId,
			aabb,
			filter,
			[](b2ShapeId shapeId, void* rawCtx) -> bool
			{
				auto* c = static_cast<OverlapContext*>(rawCtx);
				if (!b2Shape_IsValid(shapeId))
					return true;
				const entt::entity entity = DecodeEntityPtr(b2Shape_GetUserData(shapeId));
				if (entity == entt::null || entity == c->Query->ignoreEntity)
					return true;
				if (!c->Query->includeTrigger && b2Shape_IsSensor(shapeId))
					return true;
				if (c->Seen.insert(static_cast<uint32>(entity)).second)
					c->Out->push_back(entity);
				return true;
			},
			&ctx);
	}

	const std::vector<Box2DContactEvent>& Box2DPhysicsWorld::GetFrameContactEvents() const
	{
		return m_Impl->FrameContacts;
	}

	void Box2DPhysicsWorld::CollectActiveContacts(std::vector<CollisionEvent>& outContacts) const
	{
		outContacts.clear();
		std::unordered_map<uint64, size_t> indexByPair;

		auto upsertContact = [&](CollisionEvent ev, bool overwriteExisting)
		{
			if (ev.entityA == entt::null || ev.entityB == entt::null || ev.entityA == ev.entityB)
				return;
			if (ev.entityB < ev.entityA)
			{
				std::swap(ev.entityA, ev.entityB);
				ev.contactNormal = -ev.contactNormal;
				ev.relativeVelocity = -ev.relativeVelocity;
			}
			const uint64 key = MakeOrderedPairKey(static_cast<uint32>(ev.entityA), static_cast<uint32>(ev.entityB));
			auto it = indexByPair.find(key);
			if (it == indexByPair.end())
			{
				indexByPair.emplace(key, outContacts.size());
				outContacts.push_back(ev);
			}
			else if (overwriteExisting)
			{
				outContacts[it->second] = ev;
			}
		};

		for (const auto& [key, rec] : m_Impl->Bodies)
		{
			if (rec.IsSensor || rec.BodyType == ERigidBodyType::Static || !b2Body_IsValid(rec.BodyId))
				continue;

			const int cap = b2Body_GetContactCapacity(rec.BodyId);
			if (cap <= 0)
				continue;

			std::vector<b2ContactData> contacts(static_cast<size_t>(cap));
			const int count = b2Body_GetContactData(rec.BodyId, contacts.data(), cap);
			for (int i = 0; i < count; ++i)
			{
				const b2ContactData& c = contacts[static_cast<size_t>(i)];
				if (c.manifold.pointCount <= 0 || !b2Shape_IsValid(c.shapeIdA) || !b2Shape_IsValid(c.shapeIdB))
					continue;
				if (b2Shape_IsSensor(c.shapeIdA) || b2Shape_IsSensor(c.shapeIdB))
					continue;

				const entt::entity eA = DecodeEntityPtr(b2Shape_GetUserData(c.shapeIdA));
				const entt::entity eB = DecodeEntityPtr(b2Shape_GetUserData(c.shapeIdB));
				if (eA == entt::null || eB == entt::null || eA == eB)
					continue;

				const b2BodyId bodyA = b2Shape_GetBody(c.shapeIdA);
				const b2BodyId bodyB = b2Shape_GetBody(c.shapeIdB);
				const b2Vec2 velA = b2Body_IsValid(bodyA) ? b2Body_GetLinearVelocity(bodyA) : b2Vec2{ 0.0f, 0.0f };
				const b2Vec2 velB = b2Body_IsValid(bodyB) ? b2Body_GetLinearVelocity(bodyB) : b2Vec2{ 0.0f, 0.0f };

				CollisionEvent ev{};
				ev.entityA = eA;
				ev.entityB = eB;
				ev.contactPoint = vec3(c.manifold.points[0].point.x, c.manifold.points[0].point.y, 0.0f);
				ev.contactNormal = vec3(c.manifold.normal.x, c.manifold.normal.y, 0.0f);
				ev.penetrationDepth = std::max(0.0f, -c.manifold.points[0].separation);
				ev.relativeVelocity = vec3(velB.x - velA.x, velB.y - velA.y, 0.0f);
				upsertContact(ev, true);
			}
		}

		// 단일 서브스텝 내에서 접촉 후 즉시 튕겨 분리된 과도(Transient) 충돌도 누락하지 않는다.
		for (const Box2DContactEvent& beginEv : m_Impl->FrameContacts)
		{
			if (!beginEv.IsBegin)
				continue;
			CollisionEvent ev{};
			ev.entityA = beginEv.EntityA;
			ev.entityB = beginEv.EntityB;
			ev.contactPoint = vec3(beginEv.ContactPoint.x, beginEv.ContactPoint.y, 0.0f);
			ev.contactNormal = vec3(beginEv.ContactNormal.x, beginEv.ContactNormal.y, 0.0f);
			upsertContact(ev, false);
		}
	}

	const std::vector<std::pair<entt::entity, entt::entity>>& Box2DPhysicsWorld::GetSensorBeginEvents() const
	{
		return m_Impl->FrameSensorBegins;
	}

	const std::vector<std::pair<entt::entity, entt::entity>>& Box2DPhysicsWorld::GetSensorEndEvents() const
	{
		return m_Impl->FrameSensorEnds;
	}

	void Box2DPhysicsWorld::CollectActiveSensorPairs(std::vector<std::pair<entt::entity, entt::entity>>& outPairs) const
	{
		outPairs.clear();
		std::unordered_set<uint64> uniquePairs;

		for (const auto& [key, rec] : m_Impl->Bodies)
		{
			if (!rec.IsSensor || !b2Shape_IsValid(rec.ShapeId))
				continue;

			const entt::entity sensorEntity = static_cast<entt::entity>(key);

			// 1. Box2D v3 네이티브 센서 오버랩 조회
			const int cap = b2Shape_GetSensorCapacity(rec.ShapeId);
			if (cap > 0)
			{
				std::vector<b2ShapeId> overlaps(static_cast<size_t>(cap));
				const int count = b2Shape_GetSensorOverlaps(rec.ShapeId, overlaps.data(), cap);
				for (int i = 0; i < count; ++i)
				{
					if (!b2Shape_IsValid(overlaps[static_cast<size_t>(i)]))
						continue;
					const entt::entity other = DecodeEntityPtr(b2Shape_GetUserData(overlaps[static_cast<size_t>(i)]));
					if (other != entt::null && other != sensorEntity)
						uniquePairs.insert(MakeOrderedPairKey(static_cast<uint32>(sensorEntity), static_cast<uint32>(other)));
				}
			}

			// 2. Static-vs-Sensor 오버랩 후보를 Box2D BVH AABB 질의로 수집 (정밀 검사는 호출부에서 수행)
			const b2AABB sensorAABB = b2Shape_GetAABB(rec.ShapeId);
			b2QueryFilter filter = b2DefaultQueryFilter();
			filter.categoryBits = static_cast<uint64_t>(rec.CollisionLayer);
			filter.maskBits = static_cast<uint64_t>(rec.CollisionMask);

			struct SensorAabbCtx
			{
				entt::entity SensorEntity;
				uint32 SensorLayer;
				uint32 SensorMask;
				std::unordered_set<uint64>* OutSet;
			};
			SensorAabbCtx ctx{ sensorEntity, rec.CollisionLayer, rec.CollisionMask, &uniquePairs };
			b2World_OverlapAABB(
				m_Impl->WorldId,
				sensorAABB,
				filter,
				[](b2ShapeId otherShape, void* rawCtx) -> bool
				{
					auto* c = static_cast<SensorAabbCtx*>(rawCtx);
					if (!b2Shape_IsValid(otherShape))
						return true;
					const entt::entity otherEntity = DecodeEntityPtr(b2Shape_GetUserData(otherShape));
					if (otherEntity == entt::null || otherEntity == c->SensorEntity)
						return true;
					const b2Filter otherFilter = b2Shape_GetFilter(otherShape);
					if (((otherFilter.categoryBits & c->SensorMask) == 0u) ||
						((c->SensorLayer & otherFilter.maskBits) == 0u))
						return true;
					c->OutSet->insert(MakeOrderedPairKey(static_cast<uint32>(c->SensorEntity), static_cast<uint32>(otherEntity)));
					return true;
				},
				&ctx);
		}

		outPairs.reserve(uniquePairs.size());
		for (uint64 pairKey : uniquePairs)
		{
			const auto a = static_cast<entt::entity>(static_cast<uint32>(pairKey >> 32u));
			const auto b = static_cast<entt::entity>(static_cast<uint32>(pairKey & 0xFFFFFFFFu));
			outPairs.emplace_back(a, b);
		}
	}
}

template<typename T, typename... Args>
inline T& Entity::AddComponent(Args&&... args) const
{
	return GetScene()->AddComponent<T>(*this, std::forward<Args>(args)...);
}

template<typename T>
inline T& Entity::GetComponent() const
{
	return GetScene()->GetComponent<T>(*this);
}

template<typename T>
inline T* Entity::TryGetComponent() const
{
	Scene* scene = GetScene();
	return scene ? scene->TryGetComponent<T>(*this) : nullptr;
}

template<typename T>
inline bool Entity::HasComponent() const
{
	const Scene* scene = GetScene();
	return scene && scene->HasComponent<T>(*this);
}

template<typename T>
inline void Entity::RemoveComponent() const
{
	if (Scene* scene = GetScene())
		scene->RemoveComponent<T>(*this);
}

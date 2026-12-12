template<typename T, typename... Args>
inline T& Entity::AddComponent(Args&&... args)
{
	return m_Scene->AddComponent<T>(*this, std::forward<Args>(args)...);
}

template<typename T>
inline T& Entity::GetComponent()
{
	return m_Scene->GetComponent<T>(*this);
}

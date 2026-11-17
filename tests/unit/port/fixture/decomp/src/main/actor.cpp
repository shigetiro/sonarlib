#include "actor_local.h"
#include "game/shape.h"

#define DEFINE_GETTER(name, number) int name() { return number; }

Actor::Actor()
{
    m_value = 0;
}

Actor::~Actor()
{
}

int Actor::get() const
{
    return m_value;
}

void Actor::set(int v)
{
    m_value = v;
}

void Actor::set(int a, int b)
{
    m_value = a + b;
}

void Actor::scale(int v)
{
    m_value = m_value * v;
}

void Actor::scale(float v)
{
    m_value = (int)(m_value * v + 0.5f);
}

void Actor::twin(long v)
{
    m_value += (int)v;
}

void Actor::twin(char v)
{
    m_value += (int)v;
}

DEFINE_GETTER(get_seven, 7)

int Actor::operator==(const Actor& other) const
{
    return m_value == other.m_value;
}

int actor_total()
{
    Actor actor;
    actor.set(ACTOR_START, 2);
    Shape shape;
    shape.value.v = actor.get();
    return shape.value.value() + get_seven();
}

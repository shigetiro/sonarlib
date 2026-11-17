#ifndef ACTOR_LOCAL_H
#define ACTOR_LOCAL_H

#define ACTOR_START 3

class Actor {
public:
    Actor();
    ~Actor();
    int get() const;
    void set(int v);
    void set(int a, int b);
    void scale(int v);
    void scale(float v);
    void twin(long v);
    void twin(char v);
    int operator==(const Actor& other) const;

private:
    int m_value;
};

int actor_total();

#endif

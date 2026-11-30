#define _CRT_SECURE_NO_WARNINGS
#include <iostream>
#include <string>
#include <windows.h>     // для SetConsoleOutputCP / SetConsoleCP

using namespace std;

const int INF = 1e9;
const int ALP_SIZE = 256;
const int MAXN = 5000;

// ----- Глобальные переменные алгоритма Укконена -----
int root;
int count_last_added_node;
int position;
int node_suffix_link;
int remainderr;                                  // число суффиксов, ожидающих добавления
int active_node, active_edge, active_length;     // активная точка (узел, ребро, длина)

// ----- Узел суффиксного дерева -----
struct Node {
    int start;                  // начало ребра (позиция в text)
    int end;                    // конец ребра (INF у листьев)
    int suffix_link;            // суффиксная ссылка
    int next_nodes[ALP_SIZE];   // переходы: код символа -> номер узла

    int edge_length() const {
        return (min(end, position + 1) - start);
    }
};

Node tree[2 * MAXN];
char text[MAXN];

// ----- Создание нового узла -----
int new_node(int start, int end = INF) {
    Node node{};
    node.start = start;
    node.end = end;
    node.suffix_link = 0;
    for (int& i : node.next_nodes) i = 0;
    tree[++count_last_added_node] = node;
    return count_last_added_node;
}

// ----- Первый символ активного ребра -----
char symbol_active_edge() {
    return text[active_edge];
}

// ----- Запись суффиксной ссылки -----
void add_suffix_link(int node) {
    if (node_suffix_link > 0) tree[node_suffix_link].suffix_link = node;
    node_suffix_link = node;
}

// ----- Спуск по дереву, если длина активного ребра больше длины текущего -----
bool walk_down(int node) {
    if (active_length >= tree[node].edge_length()) {
        active_edge += tree[node].edge_length();
        active_length -= tree[node].edge_length();
        active_node = node;
        return true;
    }
    return false;
}

// ----- Инициализация дерева -----
void suffix_tree_initialization() {
    node_suffix_link = 0;
    count_last_added_node = -1;
    position = -1;
    remainderr = 0;
    active_node = 0;
    active_edge = 0;
    active_length = 0;
    for (int i = 0; i < 2 * MAXN; ++i) {
        tree[i].suffix_link = 0;
        tree[i].start = tree[i].end = 0;
        for (int& v : tree[i].next_nodes) v = 0;
    }
    root = active_node = new_node(-1, -1);
}

// ----- Добавление одного символа (главный шаг алгоритма Укконена) -----
void suffix_tree_extend(char symbol) {
    text[++position] = symbol;
    node_suffix_link = 0;
    remainderr++;

    while (remainderr > 0) {
        if (active_length == 0) active_edge = position;

        if (tree[active_node].next_nodes[(unsigned char)symbol_active_edge()] == 0) {
            int leaf = new_node(position);
            tree[active_node].next_nodes[(unsigned char)symbol_active_edge()] = leaf;
            add_suffix_link(active_node);
        }
        else {
            int next_node = tree[active_node].next_nodes[(unsigned char)symbol_active_edge()];
            if (walk_down(next_node)) continue;

            if (text[tree[next_node].start + active_length] == symbol) {
                active_length++;
                add_suffix_link(active_node);
                break;
            }

            int split = new_node(tree[next_node].start,
                tree[next_node].start + active_length);
            tree[active_node].next_nodes[(unsigned char)symbol_active_edge()] = split;
            int leaf = new_node(position);
            tree[split].next_nodes[(unsigned char)symbol] = leaf;
            tree[next_node].start += active_length;
            tree[split].next_nodes[(unsigned char)text[tree[next_node].start]] = next_node;
            add_suffix_link(split);
        }

        remainderr--;

        if (active_node == root && active_length > 0) {
            active_length--;
            active_edge = position - remainderr + 1;
        }
        else {
            active_node = (tree[active_node].suffix_link > 0)
                ? tree[active_node].suffix_link
                : root;
        }
    }
}


// Возвращает подстроку-метку ребра, ведущего в узел v
string edge_label(int v) {
    int s = tree[v].start;
    int e = min(tree[v].end, position + 1);
    string res;
    for (int i = s; i < e; ++i) res += text[i];
    return res;
}

// Рекурсивный вывод дерева
void print_tree(int v, const string& prefix, bool is_last, bool is_root = false) {
    if (!is_root) {
        cout << prefix;
        cout << (is_last ? "└─ " : "├─ ");
        cout << "\"" << edge_label(v) << "\"";
        cout << "  [узел #" << v;
        if (tree[v].end == INF) cout << ", ЛИСТ";
        if (tree[v].suffix_link > 0) cout << ", суфф.ссылка -> #" << tree[v].suffix_link;
        cout << "]\n";
    }

    // Собираем детей
    int children[ALP_SIZE], cnt = 0;
    for (int c = 0; c < ALP_SIZE; ++c)
        if (tree[v].next_nodes[c] != 0)
            children[cnt++] = tree[v].next_nodes[c];

    for (int i = 0; i < cnt; ++i) {
        string new_prefix = is_root ? "" : prefix + (is_last ? "   " : "│  ");
        print_tree(children[i], new_prefix, i == cnt - 1, false);
    }
}

// Проверка, есть ли подстрока в дереве
bool contains(const string& pattern) {
    if (pattern.empty()) return true;
    int node = root;
    int i = 0;
    while (i < (int)pattern.size()) {
        int next = tree[node].next_nodes[(unsigned char)pattern[i]];
        if (next == 0) return false;
        int len = tree[next].edge_length();
        for (int k = 0; k < len && i < (int)pattern.size(); ++k, ++i) {
            if (text[tree[next].start + k] != pattern[i]) return false;
        }
        node = next;
    }
    return true;
}

// Собрать все суффиксы через обход дерева (листья = суффиксы)
void collect_suffixes(int v, string current, string* out, int& count) {
    if (v != root) current += edge_label(v);
    if (tree[v].end == INF) {
        // убрать терминатор '$', если есть
        if (!current.empty() && current.back() == '$') current.pop_back();
        out[count++] = current;
        return;
    }
    for (int c = 0; c < ALP_SIZE; ++c)
        if (tree[v].next_nodes[c] != 0)
            collect_suffixes(tree[v].next_nodes[c], current, out, count);
}


//                 Пользовательский сценарий


void create_suffix_tree() {
    string my_string;
    cout << "Введите произвольную строку (без пробелов): ";
    cin >> my_string;

    if (my_string.empty()) {
        cout << "Пустая строка — нечего строить.\n";
        return;
    }

    suffix_tree_initialization();
    for (char c : my_string) suffix_tree_extend(c);
    suffix_tree_extend('$');   // уникальный терминатор

    // ---- Статистика ----
    cout << "\n================ СТАТИСТИКА ================\n";
    cout << "Исходная строка:     " << my_string << "\n";
    cout << "Длина строки:        " << my_string.size() << "\n";
    cout << "Всего узлов:         " << count_last_added_node + 1 << "\n";
    cout << "Листьев (суффиксов): " << my_string.size() + 1 << "\n";
    cout << "============================================\n\n";

    // ---- Вывод дерева ----
    cout << "Структура суффиксного дерева:\n";
    cout << "[корень]\n";
    print_tree(root, "", true, true);

    // ---- Перечисление всех суффиксов ----
    string suffixes[MAXN];
    int cnt = 0;
    collect_suffixes(root, "", suffixes, cnt);
    cout << "\nВсе суффиксы строки (через дерево):\n";
    for (int i = 0; i < cnt; ++i)
        cout << "  " << (i + 1) << ") " << suffixes[i] << "\n";

    // ---- Проверка подстрок ----
    cout << "\nПроверка подстрок (Enter — выход):\n";
    while (true) {
        cout << "Искать подстроку: ";
        string pat;
        if (!(cin >> pat)) break;
        if (pat == "-") break;
        cout << "  -> " << (contains(pat) ? "НАЙДЕНА" : "не найдена") << "\n";
    }
}

int main() {
    // Русский язык в консолиw
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    create_suffix_tree();
    return 0;
}

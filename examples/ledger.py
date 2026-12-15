class Plugin:
    def __init__(self):
        self.calls =0

    @classmethod
    def definition(cls):
        return (2, 'ledger',1,0,1,7, (
            ('read', 'ledger',0,8, False),
            ('add', 'ledger',8,8, True),
            ('borrow', 'ledger',0,8, False),
        ))

    def accept(self, state):
        return len(state) ==8

    def apply(self, op, arg, state, dependency):
        if op ==1:
            if len(arg) !=8:
                raise ValueError('add requires u64le')
            total = int.from_bytes(state, 'little') + int.from_bytes(arg, 'little')
            state = (total % (1 <<64)).to_bytes(8, 'little')
        if op ==2 and len(dependency) !=8:
            raise ValueError('no published ledger')
        self.calls +=1
        return (dependency if op ==2 else state), state

    def fini(self):
        self.calls = None
        return True

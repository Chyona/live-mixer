import { Route } from '../core/model/Models';
import { appStore, AppStore } from '../core/store/AppStore';
import { ToastOverlay } from '../core/ui/Components';
import { Theme } from '../core/ui/Theme';
import { ApiKeyScreen } from '../features/auth/ApiKeyScreen';
import { WorkDetailScreen } from '../features/exports/WorkDetailScreen';
import { WorksScreen } from '../features/exports/WorksScreen';
import { HomeScreen } from '../features/home/HomeScreen';
import { SourceLibraryScreen } from '../features/materials/SourceLibraryScreen';
import { ProfileScreen } from '../features/settings/ProfileScreen';
import { CreateScreen } from '../features/studio/CreateScreen';
import { DigitalScreen } from '../features/studio/DigitalScreen';
import { MixcutScreen } from '../features/studio/MixcutScreen';
import { OralScreen } from '../features/studio/OralScreen';
import { ProgressScreen } from '../features/tasks/ProgressScreen';
import { TasksScreen } from '../features/tasks/TasksScreen';

@Entry
@Component
struct Index {
  @State store: AppStore = appStore;

  aboutToAppear(): void {
    this.store.start();
  }

  aboutToDisappear(): void {
    this.store.stop();
  }

  private currentRoute(): Route | undefined {
    if (this.store.stack.length === 0) {
      return undefined;
    }
    return this.store.stack[this.store.stack.length - 1];
  }

  private routeName(): string {
    const route: Route | undefined = this.currentRoute();
    return route !== undefined ? route.name : '';
  }

  private routeId(): string {
    const route: Route | undefined = this.currentRoute();
    return route !== undefined ? route.id : '';
  }

  onBackPress(): boolean {
    if (this.store.apiKey.length === 0) {
      return false;
    }
    if (this.store.stack.length > 0) {
      this.store.pop();
      return true;
    }
    return false;
  }

  build() {
    Stack() {
      if (this.store.apiKey.length === 0) {
        ApiKeyScreen({ store: this.store })
      } else if (this.currentRoute() === undefined) {
        if (this.store.tab === 'home') {
          HomeScreen({ store: this.store })
        } else if (this.store.tab === 'works') {
          WorksScreen({ store: this.store })
        } else if (this.store.tab === 'tasks') {
          TasksScreen({ store: this.store })
        } else {
          ProfileScreen({ store: this.store })
        }
      } else {
        if (this.routeName() === 'source-library') {
          SourceLibraryScreen({ store: this.store })
        } else if (this.routeName() === 'create') {
          CreateScreen({ store: this.store })
        } else if (this.routeName() === 'oral') {
          OralScreen({ store: this.store })
        } else if (this.routeName() === 'digital') {
          DigitalScreen({ store: this.store })
        } else if (this.routeName() === 'mixcut') {
          MixcutScreen({ store: this.store })
        } else if (this.routeName() === 'progress') {
          ProgressScreen({ store: this.store, taskId: this.routeId() })
        } else if (this.routeName() === 'work') {
          WorkDetailScreen({ store: this.store, workId: this.routeId() })
        }
      }

      ToastOverlay({ store: this.store })
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Theme.window)
  }
}
